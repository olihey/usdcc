# The interface

![The usdcc window, with its parts numbered](images/window-numbered.png)

| | Part | What it's for |
|---|---|---|
| 1 | **Title bar** | The name of the current stage. On Windows and Linux the menus are at its left end; on macOS they are at the top of the screen |
| 2 | **Workspace button** | Shows the active workspace and switches to another ([Workspaces](#workspaces)) |
| 3 | **Tool options** | The settings of the active tool. For Move: local or world axes, and snapping |
| 4 | **Tool rail** | Select, Move, Rotate and Scale ([Tools](#tools)) |
| 5 | **Outliner** | The stage's prims as a tree |
| 6 | **Viewport** | The stage in 3D |
| 7 | **Attributes** | The values of the selected prim |
| 8 | **Side panel tabs** | Panels that stay folded away until you click their tab. The Log is here |
| 9 | **Timeline** | The current frame and playback ([Timeline](#timeline)) |
| 10 | **Status bar** | Messages, and the file your edits go to |

## Panels

The Outliner, the Viewport and the Attributes are **view panels**. Each one shows one stage,
and you can open as many of each as you like.

![The Outliner panel](images/outliner.png){ width="320" align=right }

Every view panel has the same top row:

- **☰** opens the panel's own options.
- **The stage list** chooses which open stage the panel shows.

In the Outliner, the eye at the end of a row hides or shows that prim, and the search field
and **All Types** filter the tree. A right-click on a row has more: activate, load, variants
and information about the prim.

### Arranging panels

| To | Do this |
|---|---|
| Move a panel | Drag its tab onto another panel's edge, or among another panel's tabs |
| Float a panel in its own window | Drag its tab out of the window, or click **Detach Group** in its tab bar |
| Fold a panel to a tab at the window's edge | Click the pin in its tab bar. Viewports have none |
| Close a panel | Click the **×** on its tab |
| Open a panel | Choose it in **View > View Panels** |

**View > View Panels** lists every kind of view panel:

| Panel | Shows |
|---|---|
| Viewport | The stage in 3D |
| Outliner | The prims as a tree |
| Attributes | The selected prim's values |
| Layers | The stage's layer stack, and which layer your edits go to |
| USDA | A layer of the stage, or the whole stage flattened, as USD text |
| Dependencies | The files the stage uses |
| Material Editor | A material's shading network as a node graph |
| Curve Editor, Dope Sheet | Animation curves and keys |
| Primvars, Primvar Info, Primvar Values | The data stored on geometry |
| Render Settings | The stage's render settings |
| Schemas | The schemas USD knows and the stage uses |
| Validation | Problems found in the stage |

### Side panels

Side panels belong to the application, not to a stage: the **Log**, the **Script Editor**,
**Plugins**, **Peers**, the **Render Queue** and **Swarm**. Show or hide them in
**View > Side Panels**. A folded side panel is a tab at the window's edge; click it to open
the panel over the window.

## Workspaces

A workspace is a named arrangement of panels for one kind of work. The button at the right
of the title bar shows the active one. Click it to switch. Switching changes the panels
only, never your stages, selection or edits.

| Workspace | Arrangement |
|---|---|
| **Default** | The Outliner, the viewports and the Attributes side by side: for general scene work |
| **Side by Side** | Two perspective views of the current stage, from opposite sides |
| **Four View** | Top, front and right views beside the perspective one |
| **Viewport Only** | Only the viewports: for review, screenshots or a small screen |
| **Look Dev** | The material graph under the viewports: for shading and lighting |
| **Layering** | The layer stack, what the stage depends on, and a layer's text |
| **Inspect** | Structure, values, text and schemas at once: for reading a stage someone else built |
| **Scripting** | The Script Editor and the Log beside the scene |

![The Four View workspace](images/workspace-four-view.png)

Choosing a workspace always puts the window back as that workspace defines it. To keep an
arrangement of your own, choose **Save Current Layout as Workspace...** in the same
button's menu.

![The Layering workspace](images/workspace-layering.png)

## Tools

![The tool rail and the Move tool's options](images/tools.png){ width="520" }

The tool rail at the left edge chooses what a click or drag in the viewport does:

| Key | Tool | In the viewport |
|---|---|---|
| ++q++ | **Select** | A click selects a prim |
| ++w++ | **Move** | Handles move the selected prims |
| ++e++ | **Rotate** | Handles rotate them |
| ++r++ | **Scale** | Handles scale them |

The bar above the panels shows the active tool's options. **View > Tools** and
**View > Tool Options** show or hide the two bars.

## Timeline

![The timeline](images/timeline.png)

From left to right:

| Part | What it does |
|---|---|
| Frame field | The frame shown. Drag it to scrub, or click and type a frame |
| Transport buttons | First frame, previous frame, play, next frame, last frame |
| Range start and end | The first and last frame that play, on either side of the ruler |
| Ruler | Click or drag to go to a frame. The bar under it is the playback range: drag an end to change it |
| **fps** | The stage's frame rate |
| Loop | Start again after the last frame |
| Simulate | Solve the stage's physics while playing |
| Key buttons | Go to the selection's previous or next key, and turn auto-key on or off |
| **⋮** | The timeline's options |

| Key | Does |
|---|---|
| ++ctrl+space++ | Play or stop |
| ++period++ / ++comma++ | Next or previous frame |
| ++s++ | Set a key on the selected prims' transforms |
| ++alt+period++ / ++alt+comma++ | Next or previous key |

**View > Timeline** shows or hides it.

## Settings

**Edit > Settings...** (++ctrl+comma++) has the application's settings by category, among
them **Appearance** (theme, accent color, UI scale), **Navigation** (mouse buttons),
**Shortcuts** (every key named on this page can be changed) and **Viewport**.
