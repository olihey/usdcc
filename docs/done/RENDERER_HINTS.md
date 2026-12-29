# Renderer hints: a render delegate's settings in groups

Status: built for Cycles, Arnold, RenderMan, PrismRT, MoonRay and Gatling (2026-12-25).
RenderMan's and Gatling's couldn't be tried with their delegates (§7, §10). Other renderers have
no hints (§11).

1. [The idea](#1-the-idea)
2. [The file](#2-the-file)
3. [Where hints come from](#3-where-hints-come-from)
4. [In the app](#4-in-the-app)
5. [The Cycles hints](#5-the-cycles-hints)
6. [The Arnold hints](#6-the-arnold-hints)
7. [RenderMan's options](#7-rendermans-options)
8. [The PrismRT hints](#8-the-prismrt-hints)
9. [The MoonRay hints](#9-the-moonray-hints)
10. [The Gatling hints](#10-the-gatling-hints)
11. [Not built](#11-not-built)

## 1. The idea

A Hydra render delegate lists its settings as a key, a name and a default
(`HdRenderDelegate::GetRenderSettingDescriptors()`, [VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §7):
no groups, no order worth keeping, no ranges, no description. Cycles lists 65 of them in the
order of its integrator's sockets.

A **hints file** says what the delegate doesn't: which group a setting is in, the order of the
groups and of the settings in one, which groups start folded, and for a setting a label, a
description and a range. usdcc lays the delegate's list out by it. The hints change nothing of
what is set: the keys, the types, the defaults and the values are the delegate's, and a renderer
without hints is listed as before.

The delegate's list is the truth, the hints only arrange it:

- A setting the hints don't name is still shown, in a last group **Other**.
- A key the hints name that the delegate doesn't list is ignored.

So a newer renderer with older hints loses nothing: its new settings are in Other until the
hints name them.

## 2. The file

JSON, one file for one renderer, or for several that list the same:

```json
{
  "renderer": "HdCyclesPlugin",
  "source": "tools/cycles_renderer_hints.py, from Blender 5.2.4's Render properties",
  "groups": [
    {"name": "Sampling", "keys": ["cycles:samples", "cycles:time_limit"]},
    {"name": "Sampling:Denoise", "keys": ["cycles:integrator:*denois*"], "expanded": false},
    {"name": "Light Paths:Max Bounces", "keys": ["cycles:integrator:max_bounce", "cycles:integrator:max_*_bounce"]}
  ],
  "settings": {
    "cycles:integrator:max_bounce": {
      "label": "Total",
      "help": "Total maximum number of bounces",
      "min": 0,
      "max": 1024
    }
  }
}
```

| Member | What it is |
|---|---|
| `renderer` | The delegate's plugin id (`usdcc.app.renderers()` lists them), or a list of ids: RenderMan's four delegates share a file. Required |
| `source` | Where the file is from, for whoever reads it. Not used |
| `schema` | An applied API schema whose attributes are options of the renderer (§7): its name, or `{"name": ..., "except": [keys or patterns]}` to leave some out |
| `groups` | The groups, in the order they are shown |
| `groups[].name` | The group's title. A `:` puts a group inside another, as RenderMan's `displayGroup` does: `Light Paths:Max Bounces` is Max Bounces inside Light Paths |
| `groups[].keys` | The settings of the group, in order. A key, or a pattern with `*` (any run of characters) and `?` (one character) |
| `groups[].expanded` | `false`: the group starts folded. Open without it. Only for a group inside another: a group inside no other always starts open, so the first look shows what there is |
| `settings.<key>.label` | A label in place of the delegate's |
| `settings.<key>.help` | A description, shown in the tooltip and under the setting in Settings |
| `settings.<key>.min`, `.max` | A range for a number. Either alone leaves the other end open |
| `settings.<key>.choices` | What a text setting can be: shown as a list to pick from |
| `settings.<key>.hidden` | `true`: the setting has no row. It keeps its value, and a script or a stage can set it. For one that only makes sense in another host |
| `commands` | What is said of the delegate's commands (§2.1) |

How a setting finds its group:

- **A key beats a pattern.** A setting named by its whole key is in that group, whatever
  patterns match it.
- **Among patterns, the first group wins.**
- Settings one pattern names keep the delegate's order.
- A group inside another needs no entry for its parent: `Light Paths` above has none. A parent
  that is itself inside a group can be listed without keys, to say that it starts folded. A
  group that ends up with no setting, and none in a group inside it, isn't shown.
- **A setting that comes with a group** (a schema's option, §7) stays in it when no key names
  it. A group of that name in the file is the same group: it says where the group goes and
  whether it starts folded, and the settings its keys name come first in it. The groups the
  file doesn't have follow the file's, in the order they come, the groups inside one group
  together. A setting with no group at all goes last, in Other.

What isn't taken:

- A range the delegate's own default lies outside of. Blender limits Cycles' AO Distance to
  what its interface allows; the delegate's default is the largest float.
- A range for a setting that isn't a number.
- Choices for a setting that isn't a text, or whose default isn't one of them: the delegate
  takes more than the list says, so it stays a text field.
- A file that isn't JSON, has no `renderer`, names a group twice or has a member of the wrong
  type is refused as a whole, with a warning in the log. Members the reader doesn't know are
  ignored, so a file written for a later usdcc is read.

The reader is `usdcc/usd/renderer_hints.h`: `parseRendererHints()`, `applyRendererHints()`,
`rendererSchemaOptions()`, `applyRendererCommandHints()`, and `rendererHintsDrift()`, which says
what a hints file and a list of keys don't agree on.

### 2.1 Commands

A delegate lists its commands with a description, and the name and default of each argument
(`HdRenderDelegate::GetCommandDescriptors()`). The hints say how to ask for the arguments:

```json
"commands": {
  "writeSvg": {
    "label": "Write SVG",
    "args": {
      "file": {"label": "File", "type": "saveFile", "filters": ["SVG Files (*.svg)"], "required": true}
    }
  }
}
```

| Member | What it is |
|---|---|
| `commands.<name>.label`, `.help` | A label in place of the delegate's description, and a tooltip |
| `....args.<name>.label`, `.help`, `.min`, `.max`, `.choices` | As a setting's |
| `....args.<name>.type` | For a text: `openFile`, `saveFile` or `folder`. Another one is read as any text |
| `....args.<name>.filters` | The files to pick from. A name to save to gets the extension of the filter picked |
| `....args.<name>.required` | `true`: the command can't run while it is empty |

What an entry of the Renderer menu does (`renderer_command_dialog.h`):

- **No arguments:** it runs.
- **One, a file or a folder:** the system's dialog, which asks before a file is replaced. A file to
  write is offered with the stage's name, in the folder used last, or at first beside the stage.
- **Any others:** a form with a row for each. So also for a renderer without hints.

A command that wrote a file says so in a notification with a button for its folder, and one that
failed says that. An argument of a type that a setting can't have is left to the delegate's default.

## 3. Where hints come from

A plugin names its hints files in its manifest ([PLUGINS.md](PLUGINS.md) §1), relative to its
folder:

```json
{
  "id": "org.usdcc.pack.cycles",
  "usd": ["plugin/usd"],
  "renderer_hints": ["plugin/usd/hdCycles/resources/rendererHints.json"]
}
```

- A pack is a plugin, so a renderer's pack carries the hints of its renderer.
  `tools/deploy.py` writes the manifest of a pack and names every `rendererHints.json` under
  the pack's `plugin` folder, so a pack's build only has to put the file there.
- A pack's pin says which hints it carries ([USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §4):
  `"renderer_hints": {"HdArnoldRendererPlugin.json": "plugin/arnold/hdArnold/resources"}` copies
  that file of `deps/usd-plugins/hints/` into that folder of the pack as `rendererHints.json`.
  The file is part of what names the pack's build, so a change to the hints alone is a new
  pack.
- Any plugin can carry hints for any renderer, also one it doesn't bring: a studio's plugin can
  lay out Storm's settings.
- **The first file for a renderer wins**, in the order the plugins are loaded; a second one is
  named in the log and not used.
- The files are read at the app's start, when the plugins' USD folders are registered, before
  any delegate is asked for its settings.
- The list a delegate gives is kept between runs as the delegate gives it
  ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §7); the hints are applied to it each run, so new
  hints need no new list.

## 4. In the app

`rendererSettings(pluginId)` (`renderer_settings.h`) gives the settings laid out: in the hints'
order, each with its `group`, `help` and range. `rendererSettingGroups(pluginId)` gives the
groups that have settings, a parent before the groups inside it, and whether each starts open.
The three places that show a delegate's settings follow it:

| Where | With hints |
|---|---|
| The **Viewport Renderer** panel ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §7) | A collapsible section for each group, a group inside another as a section inside its section |
| The Render Settings panel's **Renderer** tab ([FINAL_RENDER.md](FINAL_RENDER.md) §2) | The same sections (`RenderSettingsForm::setSections()`) |
| **Settings > Renderers** | A group for each, titled `Cycles / Light Paths / Max Bounces`, after the renderer's own |

- **The switch.** **Group settings**, first on Settings > Renderers and on by default
  (`USD/groupRendererSettings`), says whether the groups are used at all. The panel has it as
  **Show in Groups** in its options menu, and the tab as **Show in groups** above its rows, for
  a renderer that has hints; a renderer without has nothing to switch. It is one setting for
  all three places:
  - Off, every renderer's settings are what the delegate lists, in its order, with its labels
    and no description or range: the list as it is without hints. `rendererSettings()` gives
    that list and `rendererSettingGroups()` nothing; `hasRendererSettingGroups()` still says
    that there are groups to show.
  - A change builds an open panel and an open tab again, and puts the settings already on
    Settings > Renderers under the headings of that layout, in its order
    (`core::Settings::reorder()`, then defined again). The values, a viewport's overrides and
    the attributes on a RenderSettings prim are untouched: only where a row is shown changes.
- **A choice** (a text with `choices`, or a schema's token with allowed values, §7) is a list
  to pick from in all three places.
- **Folded state.** A section starts as the hints say. What the user folds or opens is
  remembered for the renderer, for the panel and the tab together (`RendererSettings/folded/`
  in the interface's settings), and only while it differs from the hints: hints that change a
  group's start change it for everyone who didn't touch it.
- **Rows of no group** come first, above the sections. Without hints every row is one, so the
  panel and the tab look as they did.
- **The options menu's Render Settings** of a render view panel
  ([RENDER_VIEW_PANEL.md](RENDER_VIEW_PANEL.md) §9) is the same form inside a menu, where
  sections that fold don't fit: it keeps a bold heading for each group, a group inside another
  as `Light Paths / Max Bounces`.
- **The description** is the tooltip of a row, after the key, and in Settings the text under the
  setting.
- **Python:** `usdcc.app.renderer_settings_info(renderer)` gives each `RendererSetting` with
  its `group` and `help` ([SCRIPTING.md](SCRIPTING.md)), and follows the switch: both are empty
  while it is off.

## 5. The Cycles hints

hdCycles lists `cycles:samples`, `cycles:time_limit`, `cycles:sample_offset` and every socket of
Cycles' integrator as `cycles:integrator:<socket>`. Blender shows the same integrator in its
Render properties, in panels. The hints put each setting where Blender has it.

`tools/cycles_renderer_hints.py <blender source>` writes them, from four files of Blender's
source (Cycles and its Blender add-on are Apache-2.0):

| File | What it gives |
|---|---|
| `intern/cycles/scene/integrator.cpp` | The sockets, so the keys hdCycles lists. Only bools, numbers, choices and texts: usdcc shows no array |
| `intern/cycles/blender/sync.cpp` | Which property of the add-on sets which socket |
| `intern/cycles/blender/addon/ui.py` | The Render tab's panels: which shows which property, in what order, inside which panel, and whether it starts closed |
| `intern/cycles/blender/addon/properties.py` | A property's description and range |

- **Groups** are the panels, in Blender's order. A panel inside another keeps the folded state
  Blender gives it; the panels inside no other start open here, also those Blender closes
  (Light Paths). Blender's Viewport and Render sampling panels are one group, Sampling, with
  the final render's properties.
- **Sockets Blender has no property for**, or sets from more than one (the denoiser's, the
  light contributions, a few more), are placed by hand in the tool (`BY_HAND`).
- **A range** is taken only where Blender hands the property to the socket as it is. Filter
  Glossy is the inverse of Blender's Blur Glossy, so it gets the description and no range.
- **Labels** stay Cycles' own: Blender's panel text ("Total", "Diffuse") only reads well under
  Blender's panel titles.

The tool writes two files:

- `deps/usd-plugins/hints/HdCyclesPlugin.json`: the hints. The Cycles pack's pin names them
  (§3), so its build copies them to `hdCycles/resources/rendererHints.json`.
- `test_data/cycles/renderer_setting_keys.json`: the keys they were written for.
  `renderer_hints_test.cpp` checks that the two agree, so a hand edit that leaves a setting out
  or names one that isn't there fails a test.

**When Cycles changes.** The pack is built from the standalone Cycles repository at a pinned
commit ([USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §3), which can be ahead of the Blender the hints were
written from.

- The pack's build prints what the hints and its own Cycles don't agree on: settings in no
  group, and keys of the hints that name nothing. It doesn't fail for it: such a setting is
  shown in Other.
- `tools/cycles_renderer_hints.py --check <blender or cycles source>` says the same, and exits
  with 1 when there is something.
- To update: run the tool on the source of the Blender release that matches the pin, look at
  what it reports as ungrouped, add those to `BY_HAND` if Blender has no panel for them, and
  commit both files it writes. The pack gets them with its next build.

Checked on 2026-12-25 with the Cycles pack at `3eb35f8` (5.3) and the hints from Blender 5.2.4:
the delegate lists 65 settings in usdcc, the hints name every one of them, and no key of the
hints names nothing.

## 6. The Arnold hints

`deps/usd-plugins/hints/HdArnoldRendererPlugin.json` is written by hand: there is nothing to
generate it from. MtoA lays Arnold's options out in Maya, but its layout file is Autodesk's, so
neither it nor a converted copy can ship. The groups, labels and descriptions here are usdcc's
own, for what hdArnold lists.

| Group | What is in it |
|---|---|
| Sampling | The camera (AA) samples and the samples of each kind of ray |
| Sampling > Adaptive | Adaptive sampling and its most camera samples |
| Ray Depth | The bounces of each kind, the total, and the transparency depth |
| Interactive | Progressive rendering and the viewport's frame rates |
| Subdivision | The dicing camera and its frustum culling |
| Textures | Making `.tx` files |
| Node Graphs | The background, atmosphere, AOV shaders, imagers and the shader override |
| System | The threads |
| System > Search Paths, folded | Plugins, assets, OSL includes |
| Diagnostics | The log, the reports, Abort On Error |
| Diagnostics > Ignore, folded | The fifteen switches that leave a part of the scene out |

- **Labels** are shortened where the group says the rest: Diffuse Depth is Diffuse under Ray
  Depth. The delegate's own label stays where it reads well.
- **A range** only where a number outside it means nothing: the samples and depths from 0, the
  log's verbosity from 0 to 5. Camera (AA) Samples and Threads have none: both go below zero.
- **The keys** hdArnold lists are in `test_data/arnold/renderer_setting_keys.json`, and
  `renderer_hints_test.cpp` checks the hints against them as it does Cycles'.

**When Arnold changes.** A new arnold-usd can list a setting the hints don't name, which is
then shown in Other, or drop one.

- `tools/renderer_setting_keys.py`, run inside a usdcc that has Arnold on, writes the keys the
  delegate lists and says which are in no group and which keys of the hints name nothing. It
  works for any renderer.
- To update: run it with the new pack, add the new settings to a group in the hints file by
  hand, and commit the hints and the keys.
- The Arnold pack is built outside this repository ([ARNOLD_CI.md](../in-progress/ARNOLD_CI.md)), so it
  carries the hints only once it is built again from a commit that has them. Until then the
  installed pack lists the settings as before.

Checked on 2026-12-25 with the Arnold pack of arnold-usd 7.5.4.2 on macOS: the delegate lists
52 settings in usdcc, the hints name every one of them, and no key of the hints names nothing.

## 7. RenderMan's options

hdPrman lists three settings (Max Samples, Variance Threshold, Disable Motion Blur; up to three
more with its environment variables). What a user wants to set are RenderMan's options, which
the delegate takes without listing them: any setting named `ri:<option>` becomes that option
(`HdPrman_RenderParam::UpdateLegacyOptions()`). RenderMan describes them in a schema,
`PxrOptionsAPI`, which the pack carries: 78 attributes, each with a display name, a display
group and a description, eight with their allowed values.

So the hints name the schema, and usdcc reads the options from it:

```json
{
  "renderer": ["HdPrmanLoaderRendererPlugin", "HdPrmanXpuLoaderRendererPlugin", "..."],
  "schema": {"name": "PxrOptionsAPI", "except": ["ri:hider:maxsamples", "ri:Ri:PixelVariance"]},
  "groups": [
    {"name": "Sampling", "keys": ["convergedSamplesPerPixel", "convergedVariance", "disableMotionBlur"]},
    {"name": "Render:Limits"},
    {"name": "Render:Baking", "expanded": false}
  ]
}
```

- **What becomes a setting** (`rendererSchemaOptions()`): each attribute of the schema with a
  default that is a switch, a number, a text or a token, in the schema's order. Its display
  name is the label, its display group the group, its documentation the description, its
  allowed tokens the choices. A pair, a color or a list isn't shown: 66 of RenderMan's 78 are,
  eight of them as a choice.
- **`except`** leaves attributes out. RenderMan's two are the options hdPrman lists itself as
  Max Samples and Variance Threshold, which the final render's Samples and Noise Threshold
  roles go by ([FINAL_RENDER.md](FINAL_RENDER.md) §2.2).
- **After the delegate's own.** The options are added to what the delegate lists, without one
  it lists under the same key. A delegate that couldn't be made lists nothing, and has no
  options either. With Group settings off they are still there, after the delegate's, in no
  group.
- **Handed over only once changed** (`RendererSettingInfo::option`,
  `rendererOptionDefault()`). The delegate never asked for an option, so a viewport and a
  final render don't set one that is at its default: RenderMan keeps its own. One that was
  changed and is reset is set back to the schema's default.
- **On a stage** an option is the attribute of its own name, `ri:hider:minsamples`, not one in
  the renderer's namespace: what the schema says a RenderSettings prim has, and what hdPrman
  and other applications read.
- **The groups** are the schema's. The hints say where each goes and fold Shading > Trace,
  Render > Checkpoint Render, Render > Baking and the four under Advanced. A group a later
  RenderMan adds is shown after them without a change to the file.
- **The file** is `deps/usd-plugins/hints/HdPrmanLoaderRendererPlugin.json`, for RIS and the
  three XPU delegates. The RenderMan pack's pin names it. The pack is built outside this
  repository, so it carries the hints only once it is built again.
- **Any plugin can do the same** for a renderer whose options are in a schema OpenUSD knows.

Checked on 2026-12-25: with the pack's schema and Embree standing in for the delegate, the
dialog shows the 66 options in their groups. **Not checked with hdPrman itself:** RenderMan's
licence on the machine this was written on is for another host, so its delegate can't be made
there, and whether a changed option reaches a render is only read from hdPrman's source.

## 8. The PrismRT hints

hdPrism lists 82 settings, and says in each key and label where it belongs:
`prism:paths:mnee` is "Paths: Manifold NEE through smooth glass (auto, on, off)".
`deps/usd-plugins/hints/HdPrismRendererPlugin.json` is written from that:

- **Groups** are the second part of the key: Sampling, Paths, Geometry, Materials, Denoise,
  Color, Preview, Selection, Device, each by a pattern (`prism:paths:*`), so a setting a later
  PrismRT adds is in its group without a change to the file. Five groups inside them are
  usdcc's own: Geometry > Subdivision, Displacement and Backdrop, Materials > GPU Textures,
  Device > Caches; the last three start folded. They name their settings by whole keys, which
  beat the outer group's pattern.
- **Labels** are hdPrism's without the group in front and without the brackets.
- **The brackets** are the description ("0 off"), or the choices where they list every value
  of a text setting and the default is one of them: 16 settings are a list to pick from.
  MaterialX repairs, whose brackets describe a syntax, stays a text field.
- **The keys** hdPrism lists are in `test_data/prismrt/renderer_setting_keys.json`, checked
  against the hints by `renderer_hints_test.cpp`. To update: `tools/renderer_setting_keys.py`
  in a usdcc with the new pack, then the labels of the new settings by hand.
- The PrismRT pack's pin names the file, so the pack carries it from its next build.

Checked on 2026-12-25 with the PrismRT pack 1.0.1 (`a108569`) on macOS: the delegate lists 82
settings in usdcc, the hints name every one of them, and no key of the hints names nothing.
Not checked: that hdPrism takes no other value for a setting shown as a choice. The lists are
its labels', not read from its source.

## 9. The MoonRay hints

hdMoonray has two delegates, MoonRay (through Arras, 32 settings) and MoonRay Debug (in
process, 25 of the same). `deps/usd-plugins/hints/HdMoonrayRendererPlugin.json` is one file for
both, written by hand: MoonRay has no schema for its scene variables that OpenUSD knows, and no
other application's layout to go by.

| Group | What is in it |
|---|---|
| Sampling | The sampling mode, and the pixel, light and BSDF samples |
| Sampling > Adaptive | The least and most samples and the target error |
| Ray Depth | Total, diffuse, glossy, mirror |
| Denoise | Denoising and its guides. The Arras delegate only |
| Scene | Lighting off, motion blur, double sided, decoded normals, forced polygons |
| Scene > Prune, folded | The five kinds of geometry a render can leave out |
| System | The execution mode; reserved cores and the frame rate with Arras |
| Diagnostics | The messages, the Arras log level, the RDLA output |

- **The scene variables** ([MOONRAY.md](MOONRAY.md) §7.8) are the eleven usdcc's patch to
  hdMoonray lists. One a later patch adds is shown in a group of its own, Scene Variables,
  until the hints place it.
- **Two choices:** the sampling mode (uniform, adaptive) and the execution mode (auto, vector,
  scalar, xpu). The names are from MoonRay's documentation, not read from hdMoonray's source.
- **Descriptions** of the scene variables say what MoonRay's reference says of them, in usdcc's
  words: the three sample counts are squared.
- **The keys** are in `test_data/moonray/renderer_setting_keys.json`, checked against the hints
  by `renderer_hints_test.cpp`. To update: `tools/renderer_setting_keys.py` in a usdcc with the
  new pack, then the hints by hand.
- The MoonRay pack's pin names the file, so the pack carries it from its next build.

Checked on 2026-12-25 with the MoonRay pack 2026.29.1 on macOS: both delegates list their
settings in usdcc, the hints name every one of them, and no key of the hints names nothing.
Not checked: a render with a choice changed.

## 10. The Gatling hints

hdGatling declares 16 settings, all numbers and switches.
`deps/usd-plugins/hints/HdGatlingRendererPlugin.json` is written by hand:

| Group | What is in it |
|---|---|
| Sampling | Samples per pixel, the most a sample counts, next event estimation, filter importance sampling, jittered sampling |
| Bounces | The most bounces, and the two Russian roulette settings (`rr-*`) |
| Volumes | The medium stack size and the longest volume walk |
| Camera | Depth of field, clipping planes |
| Scene | The light intensity multiplier, metres per scene unit |
| Materials | Greyscale channel to RGB, the UsdPreviewSurface presence override |

- **Labels** are hdGatling's own. The hints add a lowest value to seven numbers, and a
  description to the two material settings, from the comments in hdGatling's source.
- **Progressive accumulation**, which only a debug build of hdGatling lists, is left to Other.
- **The keys** are in `test_data/gatling/renderer_setting_keys.json`, checked against the hints
  by `renderer_hints_test.cpp`.
- The Gatling pack's pin names the file, so a pack built from it carries the hints.

**Not checked with hdGatling itself.** Gatling builds for Windows and Linux only, and the hints
were written on macOS: the keys are read from `renderDelegate.cpp` and `tokens.h` at the pinned
commit, not listed by a delegate. The source declares 16, of which two are there only with
volume sampling built in and one only with MaterialX 1.39; usdcc counted 15 on Windows
([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §7), and which one that build lacks wasn't looked
at. A setting the build leaves out only leaves its group shorter. To check:
`tools/renderer_setting_keys.py` in a usdcc with the pack, on Windows or Linux.

## 11. Not built

- **Hints for other renderers.** Storm, Embree and usdcc Render list few enough to stay a plain
  list.
- **Options that aren't one value.** RenderMan's Pixel Filter Width, Bucket Size and the other
  pairs, colors and lists of its schema.
- **Arnold's own descriptions and limits.** The Arnold core gives both for each option. usdcc
  doesn't link the core, so the hints carry descriptions written here.
- **Choices for a number.** Cycles' Denoiser Type and Sampling Pattern are numbers the
  delegate gives no names for. `choices` is for a text; names for numbers would need more.
- **A setting that depends on another** (`shownIf`): the denoiser's settings without Use
  Denoiser.
- **A filter box** in the panel and the tab.
- **Hints from the user's folder**, without a plugin.
