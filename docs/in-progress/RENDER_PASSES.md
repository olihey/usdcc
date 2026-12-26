# Render Passes

Rendering a stage several times with different objects in it: the characters alone, the set
without them, a holdout for compositing. USD describes each of these with a `UsdRenderPass`
prim. In usdcc a user makes and edits passes in the Render Settings panel, sees one in the
viewport, and renders one or all of them.

**Status:** steps 1 to 5 of §7 are built; step 6, a look at the renderer packs, isn't done.
*Tested* means run against OpenUSD 26.11 (§3.4). *From source* means read in the renderer's
code, not run.

## 1. Before this

- **`RenderPass` prims can be made and edited by hand.** The Create menu has them, `inputPasses`
  and `renderSource` have target rules ([RELATIONSHIPS.md](../done/RELATIONSHIPS.md) §3), and the
  Attribute Editor shows their collections as raw relationships and a text field.
- **Nothing read them.** Not the viewport, final renders, `usdcc_node` or `usdcc.render`.
- **AOVs are something else,** and they work: RenderVars, light path expressions and Cryptomatte
  ([FINAL_RENDER.md](../done/FINAL_RENDER.md) §4.3). They split one render's image. A pass changes what is
  in the scene.
- **The nearest thing** was several RenderSettings prims, each rendered as its own job. They
  can differ in camera, renderer, AOVs and purposes, but not in which objects are there.

## 2. What a pass says

| Property | Means | Unauthored |
|---|---|---|
| `renderSource` | The RenderSettings prim to render with | The stage's default settings |
| `collection:renderVisibility` | The objects that render | Everything |
| `collection:cameraVisibility` | The objects the camera sees directly; the others still cast shadows and reflect | Everything |
| `collection:prune` | Objects taken out before the renderer sees them | Nothing |
| `collection:matte` | Holdouts: objects that render with zero alpha | Nothing |
| `hydra:rendererName` (`HydraRenderPassAPI`) | The Hydra renderer, unless the user names one | The settings' renderer |
| `inputPasses` | Passes that must be rendered before this one | None |
| `fileName`, `command` | A pass that another program renders | A pass of this stage |

**The pass is optional everywhere.** With none chosen, everything renders as it does today, and
usdcc never picks one by itself. A pass that is named but isn't there is an error, not a render
of the full scene.

**usdcc doesn't make up for a renderer.** It tells the renderer which pass is active, and the renderer
does the rest. What a renderer doesn't support isn't faked: not by editing a stage (the user's, a
job's snapshot or an exported file), and not by adding scene indices to its chain. The render goes
ahead with what the renderer does support (§4.4). Only the user's own edits to a pass, in the panel
(§5), write to the stage.

**How collections behave** (tested), which the editor has to hide from the user:
- `includeRoot` is on for `renderVisibility` and `cameraVisibility`. "Only these" means turning
  it off.
- An expression counts only when there are no includes or excludes and `includeRoot` is off.
  Otherwise it is ignored without a word.

## 3. What the renderers do

### 3.1 The switch

`UsdImagingGLEngine::SetActiveRenderPassPrimPath()` makes a pass active on the engine the final
renderer uses. A scene index made from a stage gets the same from `HdsiSceneGlobalsSceneIndex`.
OpenUSD's own scene index applies `prune` for every Hydra renderer. The other collections are up to each
renderer's plugins.

### 3.2 Support

| Renderer | `prune` | `renderVisibility` | `cameraVisibility`, `matte` |
|---|---|---|---|
| Storm | Yes (tested) | Yes (tested) | No (from source) |
| Embree | Yes (tested) | No (tested) | No (tested) |
| RenderMan | Yes (from source) | Yes (from source) | Yes (from source) |
| Arnold | Yes (from source) | Yes (from source) | Yes (from source) |
| Cycles, Gatling, MoonRay, PrismRT, usdcc Render | Expected | No (from source) | No (from source) |
| RTX, V-Ray | No: they don't go through Hydra here | No | No |

- **A renderer without a collection** renders as if it weren't there, without a word.
- **`prune` for every renderer is new in 26.11,** the version `deps/usd.json` pins. In 26.08 only
  Storm, RenderMan and Arnold have it, so a local build needs a 26.11 install.
- **Pruning takes everything under a path,** cameras included. `prune` on `/World` with the render
  camera inside it leaves no camera.
- **Native instances are all or nothing.** An object inside one, listed on its own in "Only
  these", doesn't render: the filter tests the instance's own path (tested on Storm).

### 3.3 Expressions aren't the same everywhere

Renderers don't agree on what may be in an expression's braces:

| Evaluated by | Knows |
|---|---|
| USD (`UsdCollectionAPI`) | `isa`, `hasAPI`, `kind`, `model`, `variant`, ... |
| `prune`, and RenderMan's other collections | The same, on Hydra's prims |
| Storm's `renderVisibility`; Arnold (from source) | Hydra's only: `hdType`, `hdPurpose`, `hdVisible`, `hdHasPrimvar`, ... |

`/World/Characters// + //{hasAPI:LightAPI}` ("the characters and all lights") is right in USD, but
Storm **hid the whole scene**, characters and lights included. The only sign was an error in the log:
`No registered function 'hasAPI'` (tested).

- **The panel writes paths,** in `includes` and `excludes`. Every renderer that supports a collection reads
  those the same way.
- **An expression the user writes** goes to the renderer as it is, whether it can read it or not.

### 3.4 How it was tested

- **Embree:** through `UsdAppUtilsFrameRecorder`, which uses `UsdImagingGLEngine` without the GPU, as
  final renders do. The images' pixels were counted, from the live stage and from a flattened copy
  like a job's snapshot, with the same results.
- **Storm, and switching passes:** on a render index with `HdsiSceneGlobalsSceneIndex`, as the
  viewport does it. Switching passes and going back to none worked without rebuilding. This
  looked at the scene the renderer is handed, not at pixels. The expressions of §3.3 were tested the
  same way.
- **In usdcc, on macOS:** `prune` in Embree's final renders (`final_render_pass_embree`); looked at by
  hand, "Only These", "Everything Except" and "Remove from Scene" in Storm's final renders, and the
  first two in Storm's viewport, two viewports with a pass each.
- **Not tested:** RenderMan, Arnold, and the packs marked *expected*.

## 4. Rendering a pass

### 4.1 The job

- **A pass path** goes on `JobRequest`, `ResolvedSpec` and `RenderTask`, empty for none.
- **One job per pass.** Passes can differ in renderer, camera and size, and a job has one of each.
  Render All Passes submits one job for each pass.
- **The settings,** in this order: the ones the caller names, the pass's `renderSource`, the stage's
  default.
- **The renderer:** the one the caller names, the pass's own, the settings' (`resolvedRendererId()`).
  A pass names a Hydra renderer by its id, in `hydra:rendererName`.
- **The snapshot** is the flattened copy it is today, with the pass prim in it as the user made it.
  Packaged and shared scenes need nothing extra.
- **Errors, before the job is made:** the pass isn't there or isn't a `RenderPass`, its `renderSource`
  isn't a RenderSettings, it has a `fileName`, or it prunes the job's camera.
- **`command` is never run.** It is a command line stored in a scene file, which may come from
  anyone.

### 4.2 Output files

- **`<pass>`** is a new token: the pass's name, empty without one.
- **The default pattern** and the job's folder get `_<pass>` after the settings' name when there is a
  pass. Names without a pass stay as they are.
- **Another program's passes** (those with a `fileName`) are left out of Render All Passes.
- **A pattern without `<pass>`** would make Render All Passes write every pass to the same files when
  it is absolute. The pass's name is then added before the frame.
- **The job's title** in the Render Queue names the pass.

### 4.3 Hydra renderers

`HydraFinalRenderer` calls `SetActiveRenderPassPrimPath()` beside `SetActiveRenderSettingsPrimPath()`,
but for Storm as well. That is all: the renderer's own plugins do the rest.

**The fallback light has to know the pass.** A frame nothing would light gets Hydra's dome
([FINAL_RENDER.md](../done/FINAL_RENDER.md) §2.4), but that asked the whole stage. A pass that hides
or prunes every light would count as lit and render black, so it asks only for lights in the pass.

**"Only These" without a light in the list renders black in Storm.** The dome is added, but Storm's own
filter then hides it, and the camera light too, since neither is in the list. The note of §5.3 says that
the lights are left out; Add All Lights puts them in. A pass that *removes* every light does get the dome,
and the viewport keeps its own lights either way.

### 4.4 What a renderer doesn't support

**It is ignored, and the render goes ahead,** as `usdrecord` does. usdcc doesn't check what a renderer
supports, refuse a job or warn (§7 has that as a later improvement). §3.2 is the reference until then.

**RTX, V-Ray and Python renderers** read the file `exportRenderScene()` writes. The pass prim is in it as
the user made it, and the task has its path (`RenderTask::renderPass`, `task.render_pass` in Python). One
that doesn't read `UsdRenderPass` itself renders the full scene. Whether RTX or V-Ray does hasn't been
looked into.

### 4.5 Peers and queues

An older usdcc ignores fields it doesn't know. It would take a pass's task and **render the full
scene without an error**, so support has to be said and asked for:
- **A node says `passes: true`** in its `org.usdcc.render/node` state
  ([FINAL_RENDER.md](../done/FINAL_RENDER.md) §7.1). A queue server says it too.
- **`canRun()`** gives a job with a pass only to nodes that say it. Other jobs go anywhere, as today.
  A job with a pass can't be submitted to a queue server that doesn't say it.
- **The pass travels** in the `task` message (`taskToJson()`) and in the queue's saved jobs
  (`specToJson()`).

### 4.6 Command line and Python

| Where | What |
|---|---|
| `usdcc_node render` | `--pass <path>`, and `--all-passes` |
| `usdcc.render` | `render_frame(render_pass=...)`, `render_animation(render_pass=...)`, and `render_passes(stage)` for the list |
| A Python renderer | `task.render_pass`: the pass's path, empty without one |

The errors of §4.1 make `usdcc_node` exit with them, and the Python calls raise.

## 5. The Render Settings panel

Passes go in the Render Settings panel, not in one of their own: a pass always renders with some
settings, and the render buttons are there. The code is in
[render_settings_view_panel.h](../../src/cpp/usd/include/usdcc/usd/render/render_settings_view_panel.h) and
[render_pass_tab.h](../../src/cpp/usd/include/usdcc/usd/render/render_pass_tab.h).

```
 Pass      [ characters                      v ] [+] [Duplicate] [Delete]
 Settings  [ /Render/Settings                v ] [New]
           Used by 2 passes          [Make a Copy for This Pass]
 Renderer  [ From render settings (Arnold)   v ]
 | Pass | Output | Display | Renderer | AOVs |
   Objects   ( Everything ) ( Everything Except ) (•Only These•)
     /World/Characters                          148 prims  x
     /World/Props/Sword                           6 prims  x
     [Add Selected] [Add All Lights] [Expression…] [Select Members]
   > Remove from Scene (1)
   > Hidden from Camera (0)
   > Holdout (1)
                                                  [Show in Viewport]
 Render on [ This instance                   v ]
                                                 [Render All Passes]
                                    [Render Frame] [Render Animation]
```

### 5.1 The top rows

- **Pass:** None first, and at the start, then the stage's passes. New makes one under `/Render`. The
  panel's session keeps which one it shows.
- **Settings:** with a pass, picking one writes its `renderSource`, as an undo step. Without a pass it
  only chooses what the panel shows, as today.
- **Shared settings:** when several passes use the same RenderSettings prim, the panel says so, as an
  edit on the other tabs changes them all. The button copies the prim and points this pass at the copy.
- **Renderer:** with a pass, *From render settings* or one of the pass's own.
- **A stage without a RenderSettings prim** can still have passes. With one shown, only the Pass tab is on.
- **Delete** deletes the prim as the Outliner does: one that another layer has is deactivated, and a
  deactivated pass counts as gone everywhere.

### 5.2 The Pass tab

It is there only with a pass selected.

| In the panel | On the prim |
|---|---|
| Everything | `renderVisibility` as the schema has it |
| Everything Except | Its `excludes` |
| Only These | `includeRoot = false`, and its `includes` |
| Remove from Scene | `prune`'s `includes` |
| Hidden from Camera | `cameraVisibility`'s `excludes` |
| Holdout | `matte`'s `includes` |

- **Add All Lights** adds the paths of the stage's lights to the list, since "Only These" hides lights like
  anything else. A light made later isn't in the pass until it is added; the panel says how many aren't.
- **An expression** is typed in, or comes with the file. It is shown as text, with its members counted.
- **Adding:** Add Selected, or dragging from the Outliner. The counts and Select Members ask USD which
  prims are in the collection. **Make a List** turns an expression into the prims it chooses now.
- **Everything Except with nothing listed** is Everything on the prim, so the choice is written with the
  first prim listed.
- **The object list is a widget of its own,** so light linking and collection-based material bindings can
  use it later ([FEATURE_GAPS.md](../FEATURE_GAPS.md) §3):
  [prim_path_list.h](../../src/cpp/usd/include/usdcc/usd/prim_path_list.h).

### 5.3 Notes about the pass itself

Beside the list they are about, also when it is folded. They are about the stage, not the renderer:
- "Only These" leaves out some or all of the lights;
- the render camera is in Remove from Scene (the job is refused, §4.1);
- a listed prim doesn't exist, or is inside a native instance.

### 5.4 Render menu

Render Frame and Render Animation keep rendering the full scene with the stage's default settings.
**Render All Passes** is below them: the frame range of each pass, a job for each. It is off when the
stage has none, and the panel's button isn't there then.

## 6. The viewport

- **Show in Viewport,** and **Render Pass** in the viewport's own menu, make a pass active in one viewport.
  The button is for the active viewport, when it shows the stage. A label in the HUD has the pass's name
  while it is on, so a missing object isn't a mystery. Sessions and Duplicate keep it.
- **A pass that goes** (deleted, or its making undone) leaves the full scene, and shows again when it comes
  back. Another stage in the viewport forgets it.
- **How:** an `HdsiSceneGlobalsSceneIndex` in the chain `SharedScene::createScene()` builds, and the pass's
  path in `SceneOptions`. Viewports that show different passes don't share a scene, since `sameScene()`
  tells them apart.
- **What its renderer doesn't support** isn't shown: holdouts on Storm, or "Only These" on Embree.

## 7. Steps

Steps 1 to 5 are done.

| # | Step | Done when |
|---|---|---|
| 1 | **Reading a pass** (Qt-free): the stage's passes, their settings and renderer, what is in its collections | `usdcc_tests` cover every row of §5.2 |
| 2 | **Final renders:** the job, the output token, the command line and Python | Embree renders `prune` right in one small test, and Storm "Only These" and "Everything Except", looked at in the app; a pass that removes every light isn't black (§4.3 has the one that is); without a pass, the images and names are unchanged; the snapshot and the exported file are the same with a pass as without |
| 3 | **Peers and queues** | An instance that doesn't say `passes` never gets such a job, tested with one that leaves it out |
| 4 | **The panel:** the top rows, the Pass tab, the notes, Render All Passes | A characters-only pass can be made and rendered without the Attribute Editor, and undone |
| 5 | **The viewport** | Two viewports show two passes of one stage; checked on screen with Storm |
| 6 | **A look at the packs:** Arnold, RenderMan, Cycles, MoonRay and the others, once and by hand, not in CI | §3.2 has no *expected* or *from source* left |

**Steps 2 and 3 go in the same release.** Between them, a job with a pass renders on this instance only.

**Later, not planned here:**
- **Knowing what a renderer supports, and saying so.** A user isn't told that Embree ignores "Only These".
  Hydra can't be asked: `HdRenderDelegate::GetCapabilities()` defines motion blur and nothing else (26.11).
  A small test scene, rendered with and without each feature and compared, would tell. The panel and the
  Render Queue could then warn. Left out for now as more than it is worth, and it would make CI slower.
- `inputPasses`: ordering jobs by it. It matters once a pass uses another's images.
- Real support for the other collections in usdcc Render, which is our own renderer.
- RTX and V-Ray, if they turn out to read `UsdRenderPass`.
- An overview table for stages with dozens of passes.

## 8. Open question

**Should Render Frame (F12) follow the pass the panel shows?** This page says no: F12 does the same thing
whichever panels are open.
