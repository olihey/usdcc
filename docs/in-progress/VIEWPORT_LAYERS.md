# Viewport Layers

Two or more Hydra render delegates in one viewport, drawn over each other: Storm's wireframe over
Cycles, say, or a delegate of a studio's own that draws lines, annotations or simulation data over
whatever renderer the artist works with. The viewport's own renderer is the **base**, and this plan adds
a list of **layers** on top, each with a delegate, settings and a way to blend of its own.

**Status:** all phases are built (§9): layers are added and edited in the Renderer menu, the
Viewport Layers panel and Python, each with a pass, a blend, a render scale and settings of its own, drawn over the
viewport's renderer, picked, named in the HUD and kept by sessions. A renderer whose picture is finished draws
again only when something in it changes. They ran on macOS only (§9.3, §9.5, §9.6, §9.8, §9.9). Windows and Linux are
still to run, with the shared arena of §10 item 1. "Checked" means read in this repository, in HVT's
source or in OpenUSD's (26.11) on 2026-12-26; "spike" means `tools/hvt_spike` ran it
([HYDRA_VIEWPORT_TOOLBOX.md](HYDRA_VIEWPORT_TOOLBOX.md) §6). Everything else is an assumption
until it has been tried.

## 1. Decisions

- **A base and layers on top.** The base is the viewport's renderer as it is now, and stays what
  the gizmos and the Renderer menu are about. It is always at the bottom. A viewport without
  layers draws exactly as today.
- **Each layer draws into a framebuffer of its own,** and usdcc blends it over the base (§3). Delegates
  never draw into each other's buffers.
- **Any delegate can be a layer,** also one from a plugin or a pack, and also the base's own. None is
  special to the code.
- **A layer's scene is the same stage.** What is in it is chosen with a RenderPass prim (§4).
- **Nothing is made up for a renderer.** One that fills its background covers what is under it. This is
  [RENDER_PASSES.md](RENDER_PASSES.md) §2's rule.
- **Viewports only.** Final renders have one renderer, as now (§8).

## 2. What there is

| Piece | State |
|---|---|
| **One engine per viewport** | `HydraViewportWindow::m_engine`, a `ViewportHydra` (`viewport_hydra.h`): one render index, one delegate, one frame pass |
| **Two delegates in one frame** | Spike: Storm's wireframe over Embree, on macOS, Windows and Linux. HVT copies the first pass's color and depth into the second's buffers |
| **A second engine over any renderer** | Built: the selection overlay's Storm draws a mask into its own framebuffer, blended by our shaders ([VIEWPORT_SELECTION.md](../done/VIEWPORT_SELECTION.md) §3). Fixed to Storm and to the selection |
| **Two renders into one framebuffer** | Built: Hidden Line draws twice with the same engine ([VIEWPORT_DISPLAY.md](../done/VIEWPORT_DISPLAY.md)) |
| **How a frame reaches our framebuffer** | Checked: OpenUSD's present (`hgiInterop`) blends color by premultiplied alpha and tests depth with less-or-equal, on OpenGL and on Metal |
| **Render indices side by side** | Built: several viewports, each with a delegate, on one Hgi. Storm ones showing the same scene share an index (`SharedScene`) |

So a second `ViewportHydra` in one viewport needs no change to HVT or OpenUSD. What is new is the
blending, and everything around it that assumes one renderer.

## 3. Putting the pictures together

```
renderNow()
  base:        render()                       -> the viewport's framebuffer (color + depth)
  each layer:  cleared to transparent, far    -> the layer's framebuffer    (color + depth)
               render()
  each layer, bottom to top:
               full-screen pass               -> blended onto the viewport's framebuffer
  grid, light and camera gizmos, selection overlay, overlays, tool gizmo, HUD: as now
```

**Each layer has a blend:**

| Blend | Drawn where | Depth left for the grid and gizmos |
|---|---|---|
| **Over** (the default) | Wherever the layer has alpha, whatever is in front | The base's |
| **Depth Tested** | Where it has alpha and is not behind what is already there | The nearer of the two |

- **Opacity** multiplies the layer's picture, 0 to 100 %.
- **Why Over is the default:** depth isn't dependable across renderers. Arnold and Cycles write a distance
  where Hydra's depth belongs (§9.1), so Depth Tested can't work with either, as the base or as the layer.
  Between the others, lines on a surface come out dotted where the depths nearly tie. So a layer counts as
  on what is there up to 0.3 % of the distance behind it, as the selection overlay's lines do.
- **A layer that hides its own back side** needs no depth from the base: Storm in Hidden Line mode, or a
  line delegate that works out what is visible.
- **Color:** each picture goes through the viewport's view transform in its own frame pass, then they are
  blended as shown colors. That is how the base meets the background today. Blending before the view
  transform would be right for light added to light, but needs every delegate's linear buffer in one
  place. Not planned, but for lines in mirrors (§3.1).
- **Sizes:** a layer renders at the viewport's render scale, or at one of its own (100, 75, 50 or 25 % of the
  viewport, or of its resolution), as it's scaled when blended: sharp lines over a path tracer at 50 %, or the other way round.

**Alternatives set aside:**

- **HVT's chained passes** (`GetRenderBufferBindingsForNextPass()`), as in the spike. The next delegate
  starts from the first one's color and depth, which suits Storm, as it draws into what's there. Embree
  writes every pixel, the clear color where a ray hits nothing (checked), and other ray tracers probably
  do too, so what's below would be lost. (With a framebuffer of its own and a transparent clear color, the
  same habit gives a layer the right alpha.) It also can't blend with an opacity, or choose
  the depth test without Autodesk's OpenUSD fork (Toolbox §8 item 10).
- **Presenting every pass straight into the viewport's framebuffer.** OpenUSD's own blending is then the
  composite, with nothing to write. But the depth test can't be turned off, there is no opacity, and all
  layers have to be drawn again for each frame. Good enough for phase 0.
- **One render index with two delegates.** Hydra has no such thing: an index has one delegate.

### 3.1 Lines in mirrors

A line renderer can draw lines as a mirror shows them, on a floor that shines, say (usdcc NPR, with its setting
Reflections > Show). Such a line is ink on the thing that is reflected, so it hides reflected light and nothing
else. Blended over the finished picture it would darken the floor's own color as well, and most of all where the
floor glows and its reflection can't be seen. So these lines aren't blended. They are taken out of the base's
light before its view transform:

```
picture = picture - coverage x opacity x reflected light
```

- **The layer** hands over two pictures: `npr:direct`, which is blended as any layer's, and `npr:reflection`, whose
  alpha is the coverage. A renderer that has both AOVs is asked for them. The names are usdcc NPR's.
- **The base** hands over its reflected light as an AOV for light paths. What to ask for is a table of renderers in
  `viewport_hydra.cpp` (`reflectedLights()`), as such an expression doesn't mean the same in each. usdcc Render is
  the only one so far. This and the names of the lines' AOVs are where the code does know a renderer (§1).
- **Over any other base** the layer keeps all lines in its picture, and those in mirrors lie plainly over the base, at
  the opacity usdcc NPR's setting gives them (50 %).
- **Order:** these layers draw before the base, as its picture needs their lines, and are blended after it as before.
  When the lines change, the base makes its picture again from the samples it has, and doesn't start over.
- **Only a scene with mirrors pays for it.** Asking for another AOV starts the base's render over, once, when the first
  mirror comes and when the last one goes.
- **While the view moves** usdcc Render has no reflected light in its quick frames, and says so with an alpha of 0. A line
  then takes half of the whole color, so that it doesn't vanish, and lies on glowing parts for that long.
- **Color:** the lines darken only. A line's own color isn't added.

## 4. What a layer is

In `hydra_viewport_window.h`:

```cpp
struct ViewportLayer {
    std::string id;                  // stable, for sessions and Python
    std::string name;                // shown; the renderer's name if empty
    bool enabled = true;
    PXR_NS::TfToken renderer;
    RendererSettingValues settings;  // only what differs from the defaults, as a viewport's
    ShadingMode shading;             // Storm only, as the viewport's
    PXR_NS::SdfPath renderPass;      // empty: the full scene
    LayerBlend blend = LayerBlend::Over;
    double opacity = 1.0;
    std::optional<int> renderScale;  // percent of the viewport's size; none: the viewport's
    bool waitForPicture = false;     // a frame is shown only once this renderer has drawn it too (§5)
};
```

**The viewport's, for the base and every layer:** the stage, the time, the camera and its lens, the size,
the view transform, and the display options that say what is there (purposes, complexity, culling, scene
lights and materials). Different geometry in two layers would look like a bug.

**The layer's own:** the renderer, its settings, the shading mode, the pass, the blend, the render scale, and whether
it is waited for.

**Which prims it draws** is a RenderPass prim. `SceneOptions` already has one per scene, and OpenUSD applies
its `prune` for every Hydra renderer, so "only the characters, in this renderer" needs no filter of
ours. The base has the viewport's pass as now, and a layer without a pass draws the full scene whatever that
is. Another stage in the viewport takes the layers' passes away, as it does the viewport's. What a renderer doesn't support of a pass is as in
[RENDER_PASSES.md](RENDER_PASSES.md) §3.2.

**A layer never shows its dome light behind the scene** (decided by phase 0, §9.1). The dome still lights the
layer's objects; its map would cover the base. It is the setting the viewport's Show Dome Light Textures
has, `domeLightCameraVisibility`, always off for a layer, on the delegate and in the scene index. The base
keeps the viewport's choice.

- **Storm, PrismRT and usdcc Render** follow it. Embree and MoonRay never show the dome.
- **Cycles and Arnold ignore it,** and cover the base as soon as the stage has a dome light. If it is
  fixed, then in their packs and not in the blend, maybe later (§9.2):
  - **Cycles:** `HdCyclesSession` makes the background opaque whenever there is a dome light
    (`set_transparent(false)`, read in its source). A few lines in our patch of the pack
    (`cycles-usdcc.patch`) would make that follow the setting.
  - **Arnold:** the dome's own `primvars:arnold:camera = 0` works (run). It is on the stage's light, so it
    also hides the dome from an Arnold base. The delegate should take Hydra's setting: a patch of the pack, or
    a request to arnold-usd.
- **Until then** they cover the base in a stage with a dome light, and are right in one without. Nothing in
  the menu says so, by §1's rule.
- **Not done: taking the background out by depth or prim id.** It would work for all of them, but it cuts
  antialiased edges, hair and glass hard, and hides what the renderer meant to draw.

**Not for layers:** Color By, ambient occlusion, FXAA, the AOV picker and HVT's outline stay the base's.

## 5. What changes in the viewport

Built. Layers are not drawn over an AOV other than color, which shows the base's data.

| Now | With layers |
|---|---|
| `renderNow()` draws `m_engine` | A `ViewportLayers` class owns a `ViewportHydra`, a framebuffer and the state for each layer, and draws and blends them after the base. The window calls it once |
| `render()` presents into the bound framebuffer | The same: the layer's is bound |
| The clear color is opaque for renderers other than Storm | Transparent for a layer |
| `isConverged()` asks for another frame | Until the base and every layer have converged |
| Pausing, and stopping while off screen (`updateRendererActivity()`) | Every engine, each paused or stopped as it can |
| A stage change (`releaseStage()`), a new stage | Every engine lets go of the old stage |
| An exception from Hydra (`recoverFromEngineError()`) | A layer's switches that layer off, with a toast naming it; the base goes on |
| Solid selection, and HVT's outline, in the base's pass | A layer can cover them. With layers on, Outline is `SelectionOverlay`'s, drawn after them. Solid stays as it is |
| The HUD's progress | The base's, then each layer that hasn't converged, by name |

- **Drawing only what changed.** While one renderer refines, the others needn't draw again. A layer's framebuffer
  keeps its picture until something in it changes (`KeptPicture`): an edit of the stage, the time, the camera,
  the lights, the size, a display option, its pass, shading or settings. How it is blended isn't in it. With
  layers the base draws into a framebuffer of its own too and is kept the same way, as they are blended over
  a copy of it. Without layers it draws as before.
- **A picture is kept only if its renderer had converged right after drawing it.** Asked later, a path tracer may
  have finished since, with samples that aren't in the picture.
- **Waiting for a layer** (`waitForPicture`, off by default). Every renderer is asked for the same camera, time and
  stage in a frame, but one that works in the background, as usdcc NPR does, hands over its last picture and
  has the new one some frames later. While something moves its picture is then behind the base's. A layer that
  is waited for is asked again and again until it says it has converged, and the frame is shown after that, so the
  viewport is as slow as that renderer.
  - **For any renderer:** it only has to say when it has converged, which §6 asks for anyway.
  - **Not for ever,** as the window answers nothing meanwhile. How long depends on what there is to show before the
    renderer is done:
    - **Half a second a frame** (`kLongestWaitRefining`) for one that says how far it has got (`percentDone` or
      `progressText` in its render stats), as path tracers do. It has a picture of this frame from the start, which is
      shown as far as it is and refines from there.
    - **5 seconds** (`kLongestWaitWhole`) for any other. usdcc NPR shows its last picture until the next is whole, so
      a frame shown before that has the lines of one time over the picture of another (§9.8).
  - **Once for each change.** A picture that only refines isn't waited for again, nor is a halted renderer.
  - **Not the base.** One that refines is still behind a layer that is done (§10 item 5).
- **Hiding the base** (`setBaseShown()`). The layers then lie over the background, and the base's renderer neither
  draws nor works between frames.
  - **Only with layers.** A viewport without any always shows its renderer, and shows it again when the last layer is
    removed. With all layers switched off and the base hidden there is only the background.
  - **The layers leave their depth** in the viewport's framebuffer, as the base would, so the grid and the
    gizmos go behind what they show.
  - **Picking asks the layers only:** over lines alone, only the lines can be picked.
  - **What only the base draws goes with it:** the Solid selection style and Color By. Outline still shows.
  - **An AOV other than color** is the base's data, and is shown whatever this says.
- **Picking gives the nearest prim,** the base's or a layer's. Where they are as near it's the base's, then
  that of the layer on top. All show the same stage, so any answer is a stage path. A layer's pass can hold
  prims the base's doesn't, and in front of what the base has: this is how they're picked. A layer with the
  base's pass has the same prims, so it's asked only where the base has none, and costs a click nothing. (The
  plan was to ask the layers only where the base hits nothing. A character in a pass of its own was then
  never picked, but the ground behind it.)
- **Pictures of the viewport** (`grabFrame()`, Viewport Broadcast) read the viewport's framebuffer, so the
  layers are in them.
- **The Material Editor's preview** has no layers.

## 6. Using it

- **Renderer menu > Layers:** the layers top to bottom, each a submenu with **Show**, **Shading**
  (Storm only), **Opacity** (100, 75, 50 or 25 %), **Wait for Its Picture** (§5),
  **Settings in Viewport Renderer**, its renderer's commands and **Remove**, then **Add Layer** with the renderers and
  **Edit Layers**. A Storm layer starts in Hidden Line, as its surfaces would cover the base; another one in Smooth Shaded.
  Under the layers is the base, with **Show** (§5) and its **Settings in Viewport Renderer**.
- **The Viewport Layers panel** (`viewport_layers_view_panel.h`, type `viewportLayers`) has the list, which is put in order by
  dragging or with buttons, and the picked layer's name, renderer, shading mode, pass, blend, opacity, render scale and
  whether it is waited for. Its **Settings in Viewport Renderer**, as the one in the submenu, shows the layer's
  own values in that panel ([VIEWPORT_DISPLAY.md](../done/VIEWPORT_DISPLAY.md) §7), which goes back to the
  viewport's when the layer is removed. The base has the last row, with a tick to show or hide it. Edits apply
  at once.
  - **It follows the current stage** and shows the layers of the viewport used last on it, unless it's made for
    another stage than the current one. Its **Showing** list picks a viewport to stay on. Both are as in the Viewport
    Renderer panel, which has the same base class (`ViewportTargetViewPanel`).
  - **Edit Layers** brings forward a panel that shows this viewport already; else it sets one that is on Last Used
    Viewport; else it opens one (`ViewportLayersViewPanel::showFor()`). View Panels opens one too.
- **The HUD** names the layers that are on beside the renderer (`+ Lines, Embree`), so a strange picture isn't
  a mystery. A click on them opens the Layers menu. Each that hasn't converged has a line of its own at the
  bottom right (`Embree: converging 12%`).
- **Sessions and Duplicate** keep them, as `"layers"` in the viewport's state, and `"baseShown"` where the base is hidden. A session with a renderer
  that isn't installed keeps the layer, switched off.
- **Python,** on `usdcc.app.Viewport`: `base_shown`, `layers()`, `add_layer(renderer, name="", blend="over")` and
  `remove_layer(layer)`. A `ViewportLayer` has `name`, `enabled`, `index`, `renderer`, `shading`, `render_pass`,
  `blend` (`"over"` or `"depthTested"`), `opacity`, `render_scale` (a percentage, or None for the viewport's) and
  `wait_for_picture` to read and set, and the viewport's calls for its
  renderer's settings and commands.
- **A plugin that brings a delegate** gets a layer from the menu with nothing more to register, as Hydra
  lists its renderer. `Host` gets nothing new at first.

**A delegate made to be a layer** has to:

- write `color` with alpha, premultiplied, 0 where it draws nothing, and take the clear color it's given;
- write `depth` as Hydra defines it (0 near, 1 far) to be used with Depth Tested;
- say when it has converged, or the viewport draws for ever.

## 7. Limits

- **A scene per delegate.** Each render index syncs the stage again. The selection overlay did that before
  its filter: on a stage with 8 GB on the GPU, the second Storm took 14 GB more and stalled for 3.3 to
  4.3 s ([VIEWPORT_SELECTION.md](../done/VIEWPORT_SELECTION.md) §3). Edits and playback cost once
  per layer too. A pass that prunes is the way to a small layer.
- **Storm on Storm shares:** a Storm layer over Storm draws from the base's render index (`SharedScene`), as
  two viewports do, so the stage is synced once. Not with another pass or other Storm settings than the base's,
  nor with Color By. What Storm needs for the dome light's map is set for each picture, as the base may show it and
  a layer doesn't. When the complexity, culling, scene materials or scene lights change, the layers leave the
  index first and join it again after: the base then changes it in place and doesn't make another.
- **Renderers compete** for the GPU and the CPU, so two path tracers each refine more slowly.
- **No light between layers:** no shadows, reflections or refractions of one in another. Lines in mirrors (§3.1) are
  the exception, and are taken out of what the base reflects even where something only the base shows hides the mirror.
- **Lens effects differ.** A pinhole renderer's lines don't blur with the base's depth of field, and a
  displacement only the base knows moves its surface away from them.
- **One RenderMan per process** (`exclusive_renderers.h`). A second RenderMan layer is refused, as a second
  viewport is; the message says a layer has it.
- **RTX Render and V-Ray Render** don't go through Hydra here, so they can't be layers.

## 8. Not planned

- **Final renders with layers.** Compositing files is what AOVs and render passes are for. A delegate that
  draws lines can already be a job of its own.
- **Mattes between layers**, masks, and other blend modes (add, multiply). A new `LayerBlend` value each, if
  someone needs one. §3.1's coverage is the one matte there is.
- **A line renderer.** It was the question that led here ("a line delegate over any other delegate").
  Storm's Hidden Line as a layer covers the simplest case; a real one would have its own plan and
  follow §6.

## 9. Phases

| Phase | What | Done when |
|---|---|---|
| **0. Spike** | **Run on macOS (2026-12-26, §9.1).** In `tools/hvt_spike`, section `layers`: a second engine that isn't Storm on top, each of the packs in turn. A framebuffer each, and the blend pass | Known for each renderer: is its background transparent, is its depth right. The picture under a transparent layer is unchanged, byte for byte. Two engines in one GL context survive switches, resizes and being freed in any order, on all three platforms |
| **1. One layer** | **Built, run on macOS (2026-12-26, §9.3).** `ViewportLayers` with Over, opacity and the state of §5's table; the menu's Add Layer and check marks; sessions | Storm's Hidden Line over Cycles, and Embree over Storm, stay right through a camera move, an edit, a resize, a stage change, a pause and a renderer switch, also on Windows and Linux with a shared arena. How long `render()` blocks and how playback runs are measured in the app and written here. A viewport without layers is byte-identical to before (`tools/hvt_frames`) |
| **2. Several, and editing them** | **Built, run on macOS (2026-12-26, §9.5).** The Edit Layers dialog (a panel since 2027-01-01, §6), order, Depth Tested, a pass per layer, picking through layers, the HUD, Python | Three layers with a pass each; a prim only a layer shows can be picked; the Python tests pass |
| **3. Only what changed** | **Built, run on macOS (2026-12-26, §9.6).** Pictures kept between frames, sharing an index on Storm, a render scale per layer | A converged Storm layer isn't drawn while the base refines. The frame times with and without layers are written here |

**Tests:** the window's tests run offscreen, without GL, so they cover the list, sessions, Python and what
is asked of an engine, with a stand-in `ViewportHydra`. Pictures are compared on screen, with a script beside
`tools/hvt_frames/outline_check.py`.

### 9.1 Phase 0's results

Run on 2026-12-26 on macOS (Apple M5 Pro, OpenUSD 26.11, the packs of 26.12.10) with
`hvt_spike <folder> layers 1 <plugin id>`. A cube and a sphere in the renderer under test, 512×512, in a
framebuffer of their own cleared to transparent, blended by Over onto Storm's picture of a slab. The dome
light has an HDR map.

**The background around the objects:**

| Renderer | No light, or a distant light | Dome light | Dome light, hidden by Hydra's setting |
|---|---|---|---|
| Storm | Transparent | Opaque | Transparent |
| Embree | Transparent | Transparent | Transparent |
| MoonRay | Transparent | Transparent | Transparent |
| PrismRT | Transparent | Opaque | Transparent |
| usdcc Render | Transparent | **The dome's color with alpha 0:** added to the base | Transparent |
| Cycles | Transparent | Opaque | **Opaque** |
| Arnold | Transparent | Opaque | **Opaque;** transparent with `primvars:arnold:camera = 0` |

"Transparent" is alpha 0 and black at each of 225,110 pixels, and the base under them unchanged byte for
byte. Arnold had no licence here, and its watermark is in the picture with an alpha near 0. The rest of its
background is transparent.

**The depth,** in the renderer's own buffer, on the cube (Hydra's would be 0.8979) and in a corner:

| Renderer | Cube | Corner | |
|---|---|---|---|
| Storm, PrismRT, usdcc Render | 0.8979 | 1 | Right |
| Embree | 0.8979 | 1 | Right. Issue #223's 0 isn't there with OpenUSD 26.11: to check on Windows and Linux |
| MoonRay | 0.8979 | 1.0101 | Right; the background is past the far plane |
| Cycles | 0.09 | 10,000,000,000 | The distance, 9 units, in metres |
| Arnold | 9.0 | 115 | The distance in units. Clamped to the far plane, so everything is behind the grid: the likely cause of [#8](https://github.com/olihey/usdcc/issues/8) |

**How long `render()` held the main thread** (several renderers ran at once, so these are upper bounds):

| Renderer | The first in the process | Later ones, the longest |
|---|---|---|
| Storm | 25 ms (1.1 s for the first with a dome light) | 2 ms |
| Embree, PrismRT | Under 20 ms | 6 ms |
| Cycles | 4 ms | 94 ms |
| MoonRay | 1.2 s | 22 ms |
| usdcc Render | 0.1 to 7.3 s | 77 ms, about 35 ms on average |
| Arnold | 10.6 s, looking for a licence | 3 ms |

**Also:**
- **Each layer survived** a resize, its base being freed and made anew, and being freed itself, without
  a Hydra error.
- **Cycles needs our fix to HVT.** The spike linked HVT as Autodesk has it and crashed when it freed Cycles
  (`cmake/hvt`, "A crash when a render index of Cycles is freed"). It now builds HVT as usdcc does.
- **Soft edges are too light.** The view transform is applied to colors already multiplied by alpha, so a
  half covered pixel comes out brighter than both the object and what is behind it (§10 item 7).

**Not run:**
- Windows and Linux, and with them one `GlArena` for two engines (§10 item 1): Metal has none.
- Gatling, which isn't installed here, and RenderMan, whose licence isn't for this machine.
- The viewport's own Dome Light option, which HVT adds as a light of its frame pass, not of the stage.
- The app itself. The packs are the ones it uses, but the scene index chain is the spike's shorter one.

### 9.2 Maybe later: Cycles and Arnold with a dome light

Not part of the phases, and not to be patched yet. Both ignore `domeLightCameraVisibility`, so as a layer they
cover the base in a stage with a dome light (§4).

- **Cycles:** a few lines in `cycles-usdcc.patch`, so that `HdCyclesSession` makes the background transparent
  when the setting is off. The pack is then built again.
- **Arnold:** a patch of the pack, or a request to arnold-usd, so that the delegate sets the skydome's
  `camera` from the setting.
- **Done when** both are "Transparent" in the last column of §9.1's first table.

### 9.3 Phase 1's results

Run on 2026-12-26 on macOS (Apple M5 Pro, OpenUSD 26.11, the packs of 26.12.10) in the app, with
`tests/viewport_layers_check.py`: a small scene with a distant and a dome light.

**The pictures** of Storm's Hidden Line over Cycles, and of Embree over Storm, are right after a camera
move, an edit, a resize, the window hidden and shown, the stage closed and another opened, 50 % opacity,
and the base's renderer switched and back. Storm's lines lie on the edges Cycles draws.

**A viewport without layers** draws as before: 52 pictures of Storm (`tools/hvt_frames`, its shading modes,
display options, selection, outline) are the same byte for byte in a build without layers. Embree can't be
compared like that, as two of its pictures from one build differ too.

**What a layer costs,** in a viewport of about 1800x1400 pixels:

| Base | Layer | Camera, without | Camera, with | Playback, without | Playback, with |
|---|---|---|---|---|---|
| Cycles | Storm, Hidden Line | 7.6 ms (24.2) | 13.9 ms (16.5) | 23.8 | 23.8 |
| Storm | Embree | 4.9 ms (7.9) | 11.6 ms (14.7) | 23.8 | 23.9 |
| Storm | usdcc Render | 4.9 ms (9.9) | 15.9 ms (19.2) | 23.8 | 23.7 |
| Storm | Storm, Hidden Line | 4.9 ms (7.1) | 10.0 ms (12.9) | 23.8 | 23.8 |

The camera's column is the longest the main thread was held at each of 60 steps: the median, and the worst.
Playback's is the timeline's time changes per second on a stage of 24.

**Not run:**
- Windows and Linux: Metal has no arena, so the shared one hasn't been tried.
- The pause of a viewport (`setPaused()`), which only the Material Editor's preview has, and that has no
  layers. A hidden window halts the renderers the same way, and was run.

### 9.4 Large stages

Run on 2026-12-26 on the same machine, with `VL_TIMES=1 VL_STAGE=<file>` of the same script and the stages of
`tools/perf/make_stages.py`: 81,920 meshes of a few points (`deep_100k`), four meshes with 9 million points
(`heavy_mesh`), 10,000 instances of ten meshes and 500,000 points instanced (`instancing`), and 250 animated
cubes (`anim_1000`). Each is without the layer → with it. The times are how long the main thread is held.

| Stage | Base + layer | Layer's first picture | Memory, GB | Camera, ms | One prim moved, ms | Everything moved, ms |
|---|---|---|---|---|---|---|
| 81,920 meshes | Storm + Storm, smooth | 2.8 s | 2.1 → 3.0 | 11 → 14 | 11 → 13 | 229 → 539 |
| | Storm + Storm, Hidden Line | 3.1 s | 2.1 → 3.2 | 10 → 82 | 11 → 79 | 211 → 634 |
| | Storm + Embree | 2.4 s | 2.1 → 4.0 | 11 → 23 | 11 → 48 | 246 → 495 |
| | Storm + usdcc Render | 7.1 s | 2.0 → 15.8 | 10 → 27 | 10 → 69 | 158 → 471 |
| | Cycles + Storm, Hidden Line | 9.2 s | 3.0 → 3.9 | 15 → 93 | 175 → 162 | 1,055 → 1,470 |
| 9 million points | Storm + Storm, smooth | 0.2 s | 1.9 → 3.4 | 10 → 17 | 11 → 17 | 9 → 17 |
| | Storm + Storm, Hidden Line | 0.2 s | 1.9 → 2.4 | 10 → 123 | 10 → 105 | 10 → 110 |
| | Storm + Embree | 0.4 s | 1.9 → 4.6 | 11 → 13 | 11 → 13 | 10 → 13 |
| | Storm + usdcc Render | 0.6 s | 1.9 → 14.5 | 10 → 20 | 10 → 20 | 9 → 20 |
| | Cycles + Storm, Hidden Line | 0.5 s | 3.5 → 5.5 | 9 → 117 | 9 → 116 | 9 → 106 |
| Instances | Storm + Storm, smooth | 0.6 s | 1.5 → 2.6 | 39 → 73 | 49 → 86 | 72 → 132 |
| | Storm + Storm, Hidden Line | 0.5 s | 1.5 → 2.4 | 34 → 213 | 48 → 235 | 73 → 266 |
| | Storm + Embree | 0.5 s | 1.5 → 3.1 | 38 → 42 | 51 → 330 | 70 → 396 |
| | Storm + usdcc Render | 0.5 s | 1.5 → 12.7 | 36 → 41 | 46 → 102 | 66 → 195 |
| | Cycles + Storm, Hidden Line | 0.5 s | 2.6 → 3.5 | 32 → 189 | 549 → 542 | 589 → 841 |

**How far to trust it.** CI builds ran on the machine all the time, on up to 12 of its 18 cores. The times are the
lower of two runs' medians. The memory agreed between the runs, but for usdcc Render on the instances (7.8 and
12.7 GB). The times that need the CPU, above all with Cycles, are too high rather than too low, and single frames
of many seconds were seen with Cycles, which a quiet machine may not have. A run in which the viewport was covered
was thrown away. macOS also slowed the app down in runs longer than some 20 seconds (App Nap, as it was started
in the background), which the script has prevented only since phase 3. The playback and the Cycles row of the
instances were run again then, and the Storm layers over Storm share the scene since then: §9.6 has their times.

**What it says:**

- **A smooth layer costs the camera little** and an edit of everything about twice, as each engine syncs it (§7).
- **Hidden Line is what is slow, not the layer.** With 9 million points the main thread waits for the GPU to draw
  the lines. The viewport's own Hidden Line, without a layer, takes as long: 79, 115 and 195 ms a camera step on
  the three stages.
- **The first picture** holds the main thread for as long as the renderer takes to sync the stage: 2 to 9 s with
  80,000 meshes, under 1 s where the points are in few meshes.
- **Storm over Storm takes 0.4 to 1.5 GB more.** Both draw with one Hgi, so they share Storm's registry, and with
  it some of the buffers. usdcc Render takes 9 GB on any stage, as the viewport's own renderer too.
- **Playback** of the 250 animated cubes stays at 24 frames per second with a layer: Storm or usdcc Render over
  Storm, Embree over Storm, Storm over Cycles.

**A leak, found by it and fixed.** Each time a Storm layer over a Storm viewport was hidden, about 150 MB stayed:
its render targets. Storm frees unused textures only after a texture handle went, which render targets don't have,
and the registry they are in stays as long as the viewport draws with Storm. `collectStormGarbage()` in
`viewport_hydra.cpp` makes it look. After it the memory stays the same over six cycles.

### 9.5 Phase 2's results

Run on 2026-12-26 on macOS (Apple M5 Pro, OpenUSD 26.11) in the app, with
`tests/viewport_layers_edit_check.py`: a ground with a wall, a sphere half in the wall, a cube behind it and a
cone in front, in four passes. The base draws the first, and three layers one each.

**Depth Tested puts a scene together from its passes.** How many pixels differ from the same scene drawn whole
by the base's renderer, the grid included:

| Base and layers | Over | Depth Tested | Depth Tested, another order |
|---|---|---|---|
| Storm | 7.5 % | 0.1 % | 0.1 % |
| Storm, with Embree layers | 17.9 % | 10.6 % | 10.6 % |
| Embree | 19.5 % | 12.3 % | 12.3 % |

With Storm it's 0.05 % in an orthographic view and 0.2 % at a render scale of 50 %.

What is left with Embree isn't the depth. The outlines are the same, but its colors aren't Storm's, and its
ambient occlusion doesn't reach from one layer to another (§7).

**Picking:** a click on the cone, the sphere and the cube, which only layers have, picks each of them, over the
base's ground and beside it, with Storm and with Embree. With the layers off it picks the ground, or nothing.

**Not run:**
- Windows and Linux, as for phase 1.
- Depth Tested with the packs' renderers. Cycles and Arnold are known not to have the depth for it (§3).
- The HUD's names and progress lines on screen. Its test has them.

### 9.6 Phase 3's results

Run on 2026-12-26 on the same machine, in the app.

**Refining under a layer.** Frames per second while Cycles refines after a camera move, for five seconds, with a
Storm layer in Hidden Line (`VL_TIMES=1` of `tests/viewport_layers_check.py`):

| Stage | Without a layer | With it, drawn every frame (phase 2) | With it, kept |
|---|---|---|---|
| The small scene of §9.3 | 120 | 74 | 115 |
| 9 million points | 119 | 7.5 | 103 to 119 |
| 81,920 meshes | 120 | 15 | 110 to 120 |
| 250 animated cubes | 118 | 85 | 113 |

A frame in which the camera moves costs what it did: everything in it changes, so every layer draws.

**Storm over Storm on one render index,** smooth, with the 81,920 meshes: without the layer → with it.

| | A scene each (phase 2) | One scene |
|---|---|---|
| Memory, GB | 2.1 → 3.2 | 2.1 → 2.5 |
| The layer's first picture | 1.4 s | 0.3 s |
| Everything moved | 153 → 277 ms | 181 → 184 ms |
| Camera | 11 → 13 ms | 10 → 14 ms |

With 9 million points in four meshes it saves nothing (3.3 GB both ways): the buffers were shared already (§9.4).

**No picture is kept too long.** `tests/viewport_layers_kept_check.py` makes 29 kinds of change one after the other:
the camera, the lens, edits, lights, the display options, the pass, the selection, the layer's settings and scale,
the base's renderer. After each it compares the picture with the one after every renderer was made to draw again.
Storm over Storm, Embree over Storm and Storm over Embree show the same, within the noise of Embree (under
0.02 % of the pixels).

**Not run:**
- Windows and Linux, as for the phases before.
- The kept pictures with the packs' renderers as a layer. As the base only Cycles was run, for its times.

### 9.7 Lines in mirrors

Run on 2026-12-27 on the same machine, in the app, with builds of usdcc Render and usdcc NPR that aren't released yet
(`ucr:interactiveLightPaths` in the first, whole opacity in `npr:reflection` in the second).

- **`tests/viewport_mirror_lines_check.py`** shows a cube over a floor that is half a mirror and half a glowing pane.
  The mirror has the cube's lines. On the glow they change 27 of 255 at most, and 93 over Storm, where they aren't
  taken out of anything. Without the layer the picture is what it was.
- **On a stage** with a glowing, reflecting floor and an animated character, a frame of playback took 93 ms with the lines
  in mirrors and 96 ms without, so the step isn't what costs. At rest the picture stays the same.
- **While playing, a layer's lines can be a frame or two old:** usdcc NPR works in the background and shows its last
  picture until the next one is whole. It does over Storm too, and with no lines in mirrors, unless the layer is
  waited for (§9.8).
- **Without layers** the Storm frames of `tools/hvt_frames` are the same as before, byte for byte, but for single pixels
  after the shading was switched back and forth, which the build before has too. Embree's differ from run to run.

**Not run:** Windows and Linux, and usdcc Render on OptiX.

### 9.8 Waiting for a layer

Run on 2026-12-28 on the same machine, in the app, with usdcc NPR 26.12.1, then called usdcc Line, over Storm.
`tests/viewport_layer_wait_check.py` steps through an animation of spheres, one frame of the viewport for each time, and
compares each picture with the finished one of the same time.

| Layer | Spheres | Picture that is behind, as it is → waited for | A step, as it is → waited for |
|---|---|---|---|
| usdcc NPR | 576 | 19 to 20 % → 0 | 154 → 162 ms |
| usdcc NPR | 4,900 | 51 % → 0 | 216 → 241 ms |
| Embree, 4 samples | 144 | 3 % → 0.03 % (noise) | 146 → 655 ms |

A step has the time in it that writing the picture to a file takes, so only the difference says what waiting costs.
Embree's is mostly the wait itself, just under the limit.

**On a large stage,** on 2026-12-31: a concert with a dancer, usdcc NPR over usdcc Render, 1854 × 1386, with other work
on the machine. The lines took 0.7 to 0.9 s a frame, and 1.4 s for the first. With the half second that was the limit for every
renderer then, none of 15 played frames had its own lines. With 6 s all of them did, also the first ones after playback was
stopped and started again. usdcc Render's picture was of the right time in both.

**Not run:** Windows and Linux, and Cycles, Arnold, RenderMan, MoonRay and usdcc Render as a layer that is waited for.

### 9.9 Without the base

Run on 2026-12-28 on the same machine, in the app. `tests/viewport_base_hidden_check.py` hides the viewport's renderer
under a Storm layer in Smooth Shaded and compares the picture with Storm's as the viewport's own, the grid included. They
are the same over Storm and over Embree, at a render scale of 100 % and of 50 %. With the layer off too only the
background and the grid are left, and with the base back the picture is as before.

**Not run:** Windows and Linux, and the packs' renderers as a hidden base.

## 10. Risks and open questions

The questions were answered on 2026-12-26, after phase 0. What is left is to be tried.

**Decided:**

1. **The arena is shared if possible.** An arena holds HgiGL's framebuffer objects for one GL context, and a
   layer draws in the viewport's context with the viewport's Hgi. So the base and its layers take one
   `GlArena`, held by all of them and freed with the last (`contextArena()` in `viewport_hydra.cpp`). If that
   turns out not to work, each layer gets one of its own, current while it draws. Still to be tried on Windows
   and Linux; Metal has none.
2. **A layer hides its dome light** (§4). Cycles and Arnold need a patch for that. Not now: §9.2.
3. **How long `render()` blocks** isn't acted on. In the app a layer adds 5 to 11 ms a frame on a small scene
   (§9.3). The 35 ms usdcc Render took in the spike (§9.1) weren't seen there. On a large stage a smooth layer
   adds 3 to 34 ms, Hidden Line 70 to 190 ms, as the viewport's own Hidden Line does (§9.4).
4. **Edits sync once per engine,** on the main thread. Accepted. Playback of a small scene stays at its
   24 frames per second with a layer (§9.3), and so does one with 250 animated objects (§9.4).
5. **Lines slide over the picture** while a path tracer catches up with the camera and a Storm layer is
   already there. Accepted: the fast one isn't held back. The other way round, a slow layer over a fast base can
   be waited for (§5).
6. **The base is always at the bottom.** Swapping it with a layer means switching the renderer. It can be hidden (§5).
7. **Light edges aren't corrected** (§9.1). Nothing is done about them in the viewport.

**Open:**

8. **Where layers are kept.** In the viewport's state, as the renderer is. A studio might want them in the
   stage or as a preset. Not before someone asks.

**Elsewhere:**

- usdcc Render writes the dome light's color with alpha 0. A layer hides it, so it doesn't matter here.
  [olihey/usdcc-render#18](https://github.com/olihey/usdcc-render/issues/18).
- **Storm (OpenUSD 26.11) keeps the render targets of a renderer that goes** while another Storm renderer draws
  with the same Hgi. They share a registry that holds every texture, and it looks for unused ones only after a
  texture handle went; render targets have none. usdcc works around it (§9.4). Read in Storm's source and measured
  in usdcc, not reproduced without it. Left at that for now (2026-12-26): not reported to OpenUSD, and not looked
  up whether it is known there.
