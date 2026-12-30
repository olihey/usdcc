# A Viewport's Setup in the Stage

Saves how a viewport is set up in the stage itself: its camera, its renderer and that renderer's
settings, and the layers over it with theirs. Whoever opens the file sees the same picture. The setup
is a few prims under `/Render`, and the root layer names the one to open with.

**Status:** every phase of §10 is built (2026-12-29): the prims, the options menu's Stage Setup with
its Python calls, applying a setup when its stage opens, and the final render's commands.
*Tested* means run that day with OpenUSD 26.11's Python on a small stage laid out nearly as in §3.
*Read* means read in the source, of usdcc at `4beb8aec` or of OpenUSD. The rest is an assumption until it
has been tried.

## 1. Decisions

- **Prims under `/Render`, and a pointer in the root layer** (§3). OpenUSD has the same pair for final
  renders: `RenderSettings` prims, and `renderSettingsPrimPath`, which names the default one.
- **Separate from the final render's settings.** Each renderer in a viewport has a `RenderSettings` prim
  of its own. 32 samples in the viewport and 1024 in the final render are two prims, and changing one
  never changes the other. Values go across only when the user copies them (§6).
- **OpenUSD's own attributes wherever there is one,** then those usdcc already writes for final renders,
  and new ones only for the rest (§3.2).
- **Saved only when asked.** Orbiting or trying a renderer never changes the file, unless the user has it saved with
  the stage (§4.2). What isn't saved shows in the viewport (§4.1).
- **Opening a stage applies its setup,** unless the user turned that off (§5).
- **What makes the picture is saved.** The grid, the HUD and how one navigates stay the user's (§3.3).
- **One small schema of ours,** for the prim that holds a setup. Files work without it (§3.4).

## 2. What there is

| Where | What it keeps | Why it isn't enough |
|---|---|---|
| **Sessions** ([SESSIONS.md](SESSIONS.md) §2.4) | All of it, as JSON | In a file of its own on one machine. The stage knows nothing of it |
| **Presets** ([VIEWPORT_PRESETS.md](../planned/VIEWPORT_PRESETS.md), planned) | A look for any stage | By design not about one stage: the camera and the pass are off when saving |
| **Render settings** ([FINAL_RENDER.md](FINAL_RENDER.md) §2) | One renderer, its settings and the display options, on a prim | For final renders. A viewport takes only the camera and the resolution from it |

**In OpenUSD** there is nothing for a viewport. `UsdRender` is about renders that write images, and
its [proposal](https://openusd.org/release/wp_render_settings.html) leaves compositing out, so a stack
of renderers needs attributes of ours. Several `RenderSettings` prims on a stage are normal, and the
[guide](https://openusd.org/dev/user_guides/schemas/usdRender/overview.html) has a "preview" one as an
example.

**Elsewhere:** Omniverse Kit keeps its cameras and RTX settings in the root layer's `customLayerData`,
which its [docs](https://docs.omniverse.nvidia.com/kit/docs/omni.kit.usd_docs/latest/index.html) say
only Kit reads. usdview keeps its view settings in its own state file (read).

**Why prims and not only `customLayerData`** (tested):

| | Prims | `customLayerData` |
|---|---|---|
| The stage is flattened | Kept | Kept |
| The file is a sublayer of another | There | Not there |
| The file is referenced by its default prim | Not there | Not there |
| The camera is renamed with `UsdNamespaceEditor` | The relationship follows | The path is stale |
| Written in a sublayer | Yes | No: the root or the session layer only |

That a sublayer's metadata stays behind is right for the pointer: an asset's setups come along into
a shot, but the asset doesn't decide how the shot opens.

## 3. In the file

```usda
#usda 1.0
(
    customLayerData = {
        dictionary usdcc = {
            string viewportPrimPath = "/Render/Viewports/Main"
        }
    }
    renderSettingsPrimPath = "/Render/Settings"
)

def Scope "Render"
{
    def RenderSettings "Settings"
    {
        # The final render's, as now.
    }

    def Scope "Viewports"
    {
        def UsdccViewport "Main"
        {
            uniform int usdcc:viewport:version = 1
            rel usdcc:viewport:layers = [
                </Render/Viewports/Main/Base>,
                </Render/Viewports/Main/Lines>,
            ]

            def RenderSettings "Base"
            {
                rel camera = </World/Cam>
                uniform token[] includedPurposes = ["default", "proxy"]
                custom string usdcc:render:renderer = "HdCyclesPlugin"
                custom int cycles:samples = 32
            }

            def RenderSettings "Lines" (
                displayName = "Lines"
            )
            {
                custom string usdcc:render:renderer = "HdStormRendererPlugin"
                custom token usdcc:render:display:shading = "hiddenLine"
                custom double usdcc:viewport:opacity = 0.5
                custom rel usdcc:viewport:renderPass = </Render/Characters>
            }
        }
    }
}
```

(`cycles:samples` is an example: a setting's attribute is the one a final render reads.)

### 3.1 The prims

- **A setup** is a `UsdccViewport` prim (§3.4) under `/Render/Viewports`. A stage can have several:
  "Main", "Lighting", "Top".
- **Its relationship `usdcc:viewport:layers` is the stack,** from the bottom up. The first is the viewport's own
  renderer, the *base* of [VIEWPORT_LAYERS.md](../in-progress/VIEWPORT_LAYERS.md) §1. What it doesn't list isn't drawn,
  even if its prim is there.
- **Each renderer** is a `RenderSettings` prim inside the setup. Its name is the layer's id.
- **Names people typed** go in `displayName`, as a prim's name can't have spaces or start with a digit
  (tested). The prim's name is made from it.
- **The pointer** is `customLayerData["usdcc"]["viewportPrimPath"]`, beside `validationProfile`
  ([VALIDATION.md](VALIDATION.md)). It is named as `renderSettingsPrimPath` is: the prim's type
  and `PrimPath`. One that names nothing, or another type of prim, is ignored.

### 3.2 The attributes

**On a renderer's prim, those there are already:**

| What | Attribute | From |
|---|---|---|
| The camera looked through | `camera` (base only) | UsdRender |
| A resolution picked by size | `resolution` (base only) | UsdRender |
| Purposes | `includedPurposes` (base only) | UsdRender |
| The renderer | `usdcc:render:renderer` | FINAL_RENDER.md §2.3 |
| Its settings | `cycles:samples`, `arnold:AA_samples`, ... | FINAL_RENDER.md §2.2 |
| Shading, complexity, materials, culling, lights, dome map, view transform | `usdcc:render:display:*`. A layer has only the shading | FINAL_RENDER.md §2.4 |

`hydra:rendererName` is OpenUSD's own name for a renderer, but its schema only applies to a
`RenderPass` (read). So the renderer is named as final renders name it.

**On a renderer's prim, new:**

| Attribute | Type | Without it |
|---|---|---|
| `usdcc:viewport:enabled` | bool | On. Off on the base: it is hidden under its layers |
| `usdcc:viewport:renderPass` | relationship | The full scene |
| `usdcc:viewport:opacity` | double, 0 to 1 | 1. Not on the base |
| `usdcc:viewport:blend` | token: `over`, `depthTested` | `over`. Not on the base |
| `usdcc:viewport:waitForPicture` | bool | Off. Not on the base |
| `usdcc:viewport:renderScale` | int: 100, 75, 50, 25 | The base: Settings'. A layer: the viewport's |
| `usdcc:viewport:resolution` | token: `fill`, `renderSettings`, `own` | `fill`. `own` is `resolution` on this prim. Base only |
| `usdcc:viewport:aov`, `ambientOcclusion`, `fxaa` | token, bool, bool | The viewport's defaults. Base only |

**On the setup, the free camera,** as a session has it: `usdcc:viewport:orbit:target` (double3),
`distance`, `yaw`, `pitch`, `roll`, `fov`, `view` (token) and `orthographic` with `size`. It is there as
well when a stage camera is looked through, for going back to Persp.

It isn't a `Camera` prim. That would work in other apps, but it would be in every list of cameras,
and New in the Render Settings panel aims at the first camera it finds (read).

**`usdcc:viewport:version`** is raised when an older usdcc would misread a newer setup. It then leaves the
setup alone and says so.

### 3.3 What isn't saved

- **How the user works:** the grid, background, selection style, gizmos, HUD, safe frames, gate mask,
  camera navigation, hidden overlays.
- **What one looks into a scene with:** Color By and primvars drawn as lines.
- **A renderer's settings at that renderer's default.** Those that differ are saved, also when the
  difference comes from Settings > Renderers. This is VIEWPORT_PRESETS.md §3.3's rule, for its reasons.

The display options of §3.2 are all written, as shown, so that they don't depend on the reader's Settings.

### 3.4 The schema

A *typed* schema defines a type of prim, as `RenderSettings` is one. An *API* schema adds attributes to a
prim of another type. This plan has one typed schema, `UsdccViewport`, and no API schema.

- **It's codeless** ([SCHEMAS.md](SCHEMAS.md)): a `generatedSchema.usda` and a `plugInfo.json`
  that usdcc ships and registers. No C++ classes, and nothing to compile.
- **It has the setup's own attributes:** `usdcc:viewport:version`, `layers` and `orbit:*`, with their
  defaults and allowed values, so the Attribute Editor can show them properly.
- **Its base is `Typed`,** as `RenderSettings`' is. It has no transform or visibility.

**An app without the schema** (tested) opens the file, finds the layers and their `RenderSettings` prims, and
keeps the type's name when it saves. OpenUSD's validators have nothing against the type. What is missing
there is the defaults and the list of attributes. So a value a reader needs is always written, also when it
is the default, and usdcc knows the prim by `GetTypeName()`, which works without the schema.

**Not an API schema for the layers' attributes** (opacity, blend and so on). One that isn't registered
doesn't exist for its readers: `GetAppliedSchemas()` left out `UsdccViewportAPI` (tested). They stay
custom attributes on a standard `RenderSettings` prim. A schema can be put over them later.

**The names are for good** once files have them: `UsdccViewport`, `viewportPrimPath` and the attributes.

**Why `usdcc` is in them,** although nothing in a setup is only for usdcc: a plain `Viewport` could be
defined by another plugin or by a later OpenUSD, and two plugins with a type of the same name break that
type (SCHEMAS.md §2). The prefix says who defined it, not who may read it. Two things keep it open:

- **A setup holds nothing that only usdcc understands.** A renderer goes by its Hydra plugin's name, its
  settings by the names its own delegate gives them, and a view by a plain word (`top`). What only makes
  sense in usdcc stays out of the file (§3.3).
- **It could become a standard type.** If other apps want the same, a `Viewport` type can be proposed to
  OpenUSD. usdcc would then read both names and write the new one. Not part of the phases.

## 4. Saving

- **The viewport's options menu > Stage Setup:**
  - **Save to Stage** updates the setup this viewport was loaded from or saved to, else the one the
    root layer names. The first save makes "Main", and the stage opens with it.
  - **Revert to Saved** sets the viewport up as that setup is again, when it has changed (§4.1).
  - **Save to Stage As...** asks for a name, and whether the stage opens with it. It says so when the name
    is that of a setup there is, which it replaces.
  - **A submenu for each of the stage's setups,** as Renderer > Layers has one for each layer, with
    **Load**, **Open Stage With This**, ticked for the one the root layer names, and **Delete**. That one's
    title says that the stage opens with it.
- **Which setup a viewport belongs to** goes with a duplicate and is kept in a session, with the names of its
  layers' prims. It ends with another stage, and when the setup is deleted.
- **One undo step** for each of them, but for Load, which doesn't edit the stage. Saving what is there already
  is none.
- **Which layer:** the prims go into the edit target's layer, outside any variant that is being edited.
  The pointer goes into the root layer, or into the session layer when that is the edit target,
  as `renderSettingsPrimPath` does now. So a save can change two layers, and
  `UndoManager::applyAcrossLayers()` records both. An edit target inside a referenced asset is refused.
- **A layer's prim** is named after what the user called it, else after its renderer ("Cycles"), as the
  viewport's own ids are numbers, which no prim can be called. The writer hands those names back, and the
  viewport keeps them, so that the next save finds the same prims, also after renaming or moving a layer. A
  viewport that saves over a setup it wasn't loaded from takes the prims of layers with the same renderer.
- **What is on the prims already:** only the attributes of §3.2 and the renderer's own are changed.
  Anything else a studio put there stays.
- **A setup that a weaker layer has** can't be cleared from a stronger one: after `Clear()` its value is
  back, and only `Block()` hides it (tested). So a value no longer set is blocked where another
  layer has one.
- **A layer that was removed** takes its prim with it. One that another layer of the stage has too is only
  left out of the relationship.
- **A renderer that isn't installed** keeps its settings, which can't be read (§5), and whether it's drawn, as the
  viewport has it switched off. If it is the base, its prim goes on naming it until the user picks another
  renderer. Save to Stage As... can't take its settings along to the new setup.
- **When it can't be written** (a `.usdz`, a layer without permission to edit), the entries are off and their
  tooltip says why.

### 4.1 What isn't saved yet

A viewport that has changed since its setup was saved or loaded says so in the HUD
([VIEWPORT_HUD.md](VIEWPORT_HUD.md) §2.1): the setup's name with an asterisk, `Main*`. With the cursor on it, **Save**
and **Revert** are beside it.

- **Changed means that a load would change the viewport.** It is compared with the prims, not with a copy from the
  last save, so undoing a save shows the asterisk again, and so does someone else's edit of the setup.
- **What a load can't bring back is no change:** a renderer, a camera or a pass that isn't there, and the free text it
  left out (§5). What the setup doesn't say follows Settings, as after a load.
- **Through a stage camera** the free one isn't compared: it isn't seen, and moves along.
- **Looking around from the setup's camera is no change.** A drag there leaves the camera
  ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §2.1), but picks no other view: the HUD says `Persp ← Cam`, without an
  asterisk, and a save, also one for another change, keeps the camera in the setup. Another camera, Persp or a named
  view from the Camera menu, or an axis of the triad, is a change. A new setup, by Save to Stage As..., is what the
  viewport shows.
- **Revert** loads the setup again. It asks about free text only if there is some that the last load didn't leave out.
  In the menu it is also a way back to the setup's camera.
- **A viewport without a setup** has nothing to differ from. Nor has one that a session restored, before its first
  frame: it has its camera and renderer only then.

"Saved" is saved in the stage. The file has it once the stage is saved.

### 4.2 With the stage

**Settings > Viewport > Save the viewport setup with the stage:** Never (the default), Ask or Always. It is for the
saves a user asks for: Save Stage, its key, Save Stage As, the Layers panel's Save All, and Save All when a stage with
unsaved layers closes. Not for one layer's Save, nor for a script's.

- **Which viewports:** those that use a setup and have changed from it. Of two with the same setup, the one used last.
  One that uses none leaves the stage's setups alone.
- **A stage without any setup** gets its first, of the viewport used last, and opens with it. With Ask, only when the
  stage has something else to save, and a no is for as long as the stage is open.
- **Always** makes a changed view something to save: Save Stage is there for it alone.
- **Ask** has three answers: with it, without it, and Cancel, which saves nothing.
- **It is Save to Stage** (§4), so it goes into the edit target's layer and is an undo step.
- **Not when the edit target isn't saved with the stage:** the session layer, a layer in memory or a shared stage's
  edits. The stage is saved without it. With Always, a toast says so.
- **A stage in memory** has no file, so only Save Stage As does it.

## 5. Opening

**Settings > Viewport > The stage's viewport setup:** Apply (the default), Ask or Ignore. Ask is a dialog
once the stage is drawn, as a toast can't have an answer.

- **When:** once, for the first viewport that shows the stage after it was opened. A second viewport starts
  as now and can load a setup from the menu, as a stack of renderers twice costs their memory twice. A stage
  opened behind the others, which no viewport shows yet, is set up when one does. The one on the command line
  is, once the layout is restored. Not a stage a session restores, nor the one Save Stage As switches to.
- **The order,** strongest first:
  1. a session, which restores what the user had;
  2. `HD_DEFAULT_RENDERER`, for the base's renderer;
  3. a camera the workspace gave the viewport;
  4. the stage's setup;
  5. the camera of the final render's settings, when the setup says nothing of a camera. One saved with the
     free camera has that;
  6. Settings.

  With 2, a save keeps the setup's own renderer, until the user picks another.
- **A renderer that isn't installed:** as the base, the viewport keeps its own and a toast says so. As a
  layer it is there, switched off, as in a session.
- **A camera or pass that is gone:** the free camera, or the full scene, with a toast.
- **Afterwards the viewport isn't linked to the prims.** An undo, or a change by someone else in a shared
  stage, doesn't change what a viewport shows. Load does.

**A file must not be able to do harm by being opened.** Some renderers' settings are paths: Arnold's
delegate has `log:file`, `stats:file` and `plugin_searchpath` among its names (seen in the library).
From a stranger's file, the first two could write files and the third could load code. So:

- **Applied by itself:** bools, numbers, and texts that are one of the setting's choices.
- **Free text** isn't, and a toast says how many settings were left out. Load from the menu lists them
  and asks. Save to Stage keeps them in the setup, so that opening and saving doesn't take them away.

## 6. Viewport and final render

Two commands in the Stage Setup menu, each of which copies once:

| Command | Copies | To |
|---|---|---|
| **Use for Final Render** | The base's renderer and the settings set in this viewport | The stage's default `RenderSettings` prim, made if there is none. One undo step |
| **Take from Final Render** | The renderer and its authored settings from that prim, a setting it doesn't have from its role | This viewport, in place of what it set for that renderer. Nothing is written to the stage |

- **The camera, resolution, purposes and products stay** as each has them.
- **A setting this viewport doesn't set is cleared** on the prim, with its role, so that the final render uses
  what the viewport does. Two things stay: another renderer's settings, and free text the viewport doesn't
  set, as files are the final render's own.
- **Free text** is asked about when it is taken, as Load does (§5).
- **A value that a stronger layer has** can't be written: the command says so and changes nothing.
- **The renderer's attribute and its role's** are both written to the final render's prim, as a render
  view panel's Save to Stage does (FINAL_RENDER.md §2.2). A setup's own prims get no roles.
- **Take from Final Render is off** when that prim's renderer isn't a Hydra one: RTX and V-Ray don't draw in
  a viewport.

**Not planned: a live link.** `inherits = </Render/Settings>` on the base's prim works: values come from
the final render's prim, follow it, and the prim's own win (tested). The file's layout wouldn't change
for it. But the user would have to be shown where each value comes from.

## 7. What must not see these prims

A setup adds `RenderSettings` prims, and usdcc takes the first one it finds when `renderSettingsPrimPath`
isn't set. A viewport's draft settings would then be the final render's.

- **The rule:** a `RenderSettings` prim whose parent is a `UsdccViewport` is a viewport's.
- **Two functions look for one** (read), and both have to leave these out: `renderSettingsPrims()` in
  `render_spec.cpp`, which final renders, `usdcc_node` and the Render Settings panel use, and
  `stageRenderSettings()` in `camera_framing.cpp`, for the opening camera and resolution.
- **Naming one still works:** `usdcc_node render` with a viewport's prim renders it. So does
  OpenUSD's `usdrecord --renderSettingsPrimPath` (tested), which has to be told the renderer.
- **Other apps** may take the first prim as well. A stage with a `renderSettingsPrimPath` is safe, so
  saving a setup into one that has final render settings but no such metadata sets it, to the prim
  usdcc uses now.
- **Job snapshots** are flattened stages, so setups are in them, unused.

**They don't disturb a render** (tested in phase 1, with OpenUSD's `UsdImagingGLEngine`, which has the same
scene indices from the stage as the viewport, but not in the viewport itself). In Embree, Cycles and
Arnold, a finished picture stayed finished when a setup was made, its settings, camera or resolution were
changed, or the root layer named it. Moving a sphere restarted each of them, as it should. Two
things did restart a render, once: removing a setup in Arnold, and setting `renderSettingsPrimPath` in all
three, which that engine reads and the viewport doesn't. So no scene index has to hide these prims. The
other renderer packs weren't tried.

## 8. Python

```python
viewport = usdcc.app.active_viewport()
viewport.save_to_stage()                       # as the menu: gives the setup's path
viewport.save_to_stage("Lighting", open_with=False)
viewport.stage_setups()                        # ["/Render/Viewports/Main", ...]
viewport.load_from_stage("Lighting")           # by name or path; gives the attributes it left out
viewport.load_from_stage("Lighting", free_text=True)
viewport.use_for_final_render()                # gives the RenderSettings prim's path
viewport.take_from_final_render()              # gives the attributes it left out; free_text=True takes them
```

## 9. Code

| Part | Where |
|---|---|
| Between a setup and its prims, without widgets: `readViewportSetup()`, `writeViewportSetup()`, `viewportSetups()`, `stageViewportSetup()` and `setStageViewportSetup()` for the pointer, `freeTextSettings()` for §5 | [viewport_setup.h](../../src/cpp/usd/include/usdcc/usd/render/viewport_setup.h) in `usdcc_render`, beside `render_spec.h`, whose readers and writers it uses |
| The type and §7's rule: `isViewportSetup()`, `isInViewportSetup()` | [viewport_schema.h](../../src/cpp/usd/include/usdcc/usd/viewport_schema.h) in `usdcc_usd`, as `camera_framing.cpp` needs them too |
| A viewport's state to and from a setup, saving, loading and deleting one, and the menu | `ViewportViewPanel`, in [viewport_stage_setup.cpp](../../src/cpp/usd/src/viewport_stage_setup.cpp) |
| What has changed, and saving it with the stage: `stageSetupChanged()`, `revertStageSetup()`, `saveSetupsWithStage()` | `ViewportViewPanel`, in `viewport_stage_setup.cpp`. `saveStageInteractively()` and `saveStageAsInteractively()` (`save_stage_as.cpp`), `confirmUnsavedLayers()` and `LayerEditorViewPanel::saveAll()` call the last. The HUD's label is `HudItem::StageSetup` |
| The schema | `resources/schemas/usdccViewport/`, copied by `tools/deploy.py`. `installSettings()` registers it before the first stage opens, in the app and in `usdcc_node`. The Create menu leaves the type out, as a prim made there would hold nothing |
| Applying it at opening | `ViewportViewPanel::openWithStageSetup()`, which `viewportOnStageOpened` (`stage_viewports.cpp`) calls for a stage that opens, and `restoreSession()` (`restore.cpp`) for the one on the command line |
| The settings, `Viewport/stageSetup` and `Viewport/stageSetupOnSave` | `defineViewportDisplaySettings()` |
| The final render's commands: `readFinalRenderer()` and `writeFinalRenderer()`, and the menu's `useForFinalRender()` and `takeFromFinalRender()` | `viewport_setup.h`, and `ViewportViewPanel` in `viewport_stage_setup.cpp` |
| Python | `usdcc.app.Viewport`, `app.py` |

Presets need the same split of a viewport's state into parts (VIEWPORT_PRESETS.md §8). Whichever is
built first makes it for both.

## 10. Phases

| Phase | What | Done when |
|---|---|---|
| **1. The prims** *(done)* | The schema, reading and writing a setup, §7's rule, whether these prims disturb a render | A setup written and read again is the same, for each field of §3.2. Also over one in a sublayer, in a flattened stage, and with the schema not registered. A stage whose only `RenderSettings` prims are a viewport's renders and opens as one without any |
| **2. The menu** *(done)* | Save, Save As, Load, Delete, the pointer, undo, Python | A viewport with Cycles, two layers and a pass comes back whole after closing and opening the stage and loading the setup. Undo leaves the layers as they were |
| **3. Opening** *(done)* | The setting, the order of §5, free text left out | Each line of the order has a test. A stage with `arnold:log:file` in its setup writes no file when opened |
| **4. Final render** *(done)* | The two commands of §6 | Copying there and back gives the same values, and changing one side afterwards leaves the other |

The tests run offscreen, as they compare prims and state, not pictures. Phases 2 to 4 are also looked at on
screen: `tests/viewport_stage_setup_check.py` saves a setup, opens the file again with each choice of the
setting and from the command line, and compares the pictures. The viewport has a renderer with settings
changed, two Storm layers, one of a pass, and a camera. The share of the pixels that differed
(2026-12-29, macOS):

| | Embree | Cycles, 1 sample and no bounces | Arnold, 1 AA sample and no diffuse bounces |
|---|---|---|---|
| Ignored | 22 % | 21 % | 21 % |
| Loaded, asked, or applied | at most 0.002 % | none | none |
| Named on the command line, which is another run of the app | 0.002 % | none | 3.3 %, all in the watermark |
| The base's renderer taken back from the final render | 0.002 % | none | none |
| The base's settings reset, to show that the picture depends on them | 0.002 %: it doesn't show them | 1.9 % | 0.1 % |

Arnold had no licence. Its watermark's grain is another one in each run: two runs without a saved setup
differed by 3.3 % too.

**A setup that names Arnold's log file** (`arnold:log:file`) was tried by hand as well. The file wasn't
written when the stage opened, nor by Load or Take from Final Render without the free text, which both
said that they left it out. It was with the free text. The tests have a stand-in for Arnold, with a
`log:file` of its own.

Phase 1's are `viewport_setup_test.cpp`, run twice: in `usdcc_tests` without the schema, and in
`usdcc_viewport_schema` with it. The other phases' are in `viewport_stage_setup_test.cpp`.

**The schema's two generated files** come from its `schema.usda` by `usdGenSchema` (SCHEMAS.md §2), with
`plugInfo.json`'s three placeholders filled in as in the file that is there. Run it again after a change.

## 11. Open questions

1. **Should usdcc read Omniverse's `cameraSettings`,** for the first view of a file from Kit? Small, and only
   reading. Not part of the phases.
2. **A setup per user** in a shared stage? They can save under their own names. Nothing more until someone asks.
