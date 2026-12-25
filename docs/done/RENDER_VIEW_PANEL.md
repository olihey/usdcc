# Render View Panel

A view panel that shows its stage rendered by another renderer: native C++ RTX or
V-Ray in a helper process. The app makes the panel, and a plugin supplies the renderer. The
panel is the renderer-independent part:
- the toolbar and the image;
- following the viewport's camera, the panel's size and the stage's edits.

The renderer does the rendering, behind a handful of hooks.

- **C++:** [usdcc::usd::RenderViewPanel](../../src/cpp/usd/include/usdcc/usd/render_view_panel.h),
  in `usdcc_usd_ui`.
- **Python:** `usdcc.ui.RenderViewPanel` ([ui.py](../../src/python/usdcc/ui.py)), hosted by
  [ScriptedRenderViewPanel](../../src/cpp/scripting/include/usdcc/scripting/scripted_render_view_panel.h).
- **Used by:** the V-Ray Render and RTX Render plugins ([VRAY_RENDER.md](VRAY_RENDER.md), [RTX_RENDER.md](RTX_RENDER.md)).

Plugins don't share code with each other. Anything two renderers both need belongs here.
Each renderer owns its engine lifetime, stage transfer, presentation and settings.
RTX supplies a native GPU surface through `setPresentationWidget()` and uses
`showPresentedFrame()` for shared image controls. V-Ray retains the CPU image and
Python hooks. `setLocalCamera()` selects a panel-local Free Camera and coalesces
updates without editing scene cameras; duplicated panels can copy it independently.

## 1. The panel

The toolbar holds icons only, each with a tooltip:

| Icon | What it does |
|---|---|
| ▶ Render / ■ Stop | Calls the renderer's `start()` / `stop()`; the icon shows which one a click does. While `setup_problem()` gives a reason, Render shows it and stays off |
| ⟳ Refresh | `reload()`: send the whole stage again |
| *(the renderer's own)* | Icon buttons `create_toolbar(layout)` adds; choices belong in the options menu |
| 💾 Save Image… | PNG, JPEG or TIFF of the image shown (display colors, through the view transform), or OpenEXR, linear: the renderer's linear image without it ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §6) |
| ⚙ Settings… | The Settings dialog at the renderer's `settings_category`; hidden without one |

**View Transform** in the options menu picks the panel's OCIO view, as a viewport's does:
Default (Settings'), then the display's views. Sessions keep it (`{"colorView": name}` in the
panel's state) and Duplicate copies it.

The other controls are in the options menu (☰, which can be pinned beside the panel, where
Camera, Resolution and a renderer's own choices are drop-downs):

| Entry | What it does |
|---|---|
| Camera | **Viewport Camera**: the viewport the user last clicked in, when it shows this panel's stage. Or one of the stage's `UsdGeom.Camera` prims; the list follows the stage |
| Resolution | **Fit Panel** at full, ½ or ¼ of the image area (in device pixels), or 1280 × 720 or 1920 × 1080. The longest side is at most 8192 |
| Update on Edits | Edits reach the renderer (`stage_edited()`), `edit_delay()` after the last one |
| *(the renderer's own)* | What `populate_options_menu(menu)` adds (C++: `populateRendererOptions()`), such as RTX's Fit to View |
| Render Settings | The renderer's settings, as a form, with ↺ back to the default on each, Reset All, Load from Stage and Save to Stage (§9). Only for a renderer that has some |
| *Renderer* Settings… | As the ⚙ icon |

A pinned options menu follows changes made elsewhere: a renderer that changes one of its
choices calls `options_changed()` (C++: `notifyOptionsChanged()`).

- **Status line:** the renderer's state (`set_state()`), the seconds since the last reload or
  camera change, and the image's size.
- **Errors:** an error shows in the status line. A fatal one also stops rendering and shows in
  the image area, and from Python a sticky toast says so too. Logging stays the renderer's: it
  knows its log's name.
- **Closing the tab** only hides a panel, as with every view panel. Rendering stops there and
  then.
- **The renderer's `close()`** runs when the panel is deleted: by File > Close Stage, by a
  plugin reload, or at quit.

## 2. The camera

A `RenderCamera` is the camera at the image's aspect ratio:
- `transform`: camera-to-world;
- `fov_x`, `fov_y`: in degrees;
- `aspect`, `near`, `far`;
- `orthographic` and `ortho_width`;
- `prim`: the camera prim, or None.

Which camera it is:
- **The viewport's:** its vertical field of view (45°) is kept, so a wider image shows more
  at the sides.
- **A camera prim's:** `UsdGeom.Camera.GetCamera()` at the panel's time (§8). Its horizontal
  field of view is kept, as its aperture frames it. An orthographic one's `ortho_width` is
  its horizontal aperture in scene units.
- **No viewport on the stage:** the last camera sent. Before any, 10 units back from the
  origin, as a new viewport starts.

When it's sent:
- Camera moves reach `camera_changed()` at most every 30 ms.
- A new image size reaches `size_changed()` 150 ms after a resize stops. A
  `camera_changed()` follows it, for the new aspect ratio.

`usdcc.app.active_viewport_camera()` uses the same viewport code (`viewportRenderCamera()`).

C++ renderers can call `setLocalCamera(RenderCamera)` to add/select **Free Camera**.
It holds viewing state in the panel and coalesces camera callbacks at the same
30 ms interval, without changing an authored camera or the followed viewport.
`usesLocalCamera()` reports whether it is selected. Existing viewport/prim choices
remain available, and a stage change discards the local camera. The native RTX
plugin uses this for image navigation; ordinary Python render panels keep their
existing behavior.

## 3. Edits

The panel collects the stage's change notices while Update on Edits is on. It calls
`stage_edited(resynced, changed)` with all of them at once, `edit_delay()` (500 ms at first)
after the last.

- **By default, an edit calls `reload()`.**
- **A renderer that can update in place overrides `stage_edited()`.** For example, an RTX
  renderer writes a changed transform instead of loading the stage again.

So whether an edit means a reload is the renderer's choice, not the panel's. A resync also
refreshes the Camera list, with Update on Edits on or off.

## 4. A renderer in Python

```python
import usdcc.app, usdcc.ui

class MyRenderPanel(usdcc.ui.RenderViewPanel):
    renderer_name = "My Renderer"      # "Press Render to render the stage with My Renderer."
    settings_category = "My Renderer"  # what Settings… opens

    def start(self):
        width, height = self.render_size()
        camera = self.camera()
        ...                            # render; later, from a signal:
        self.show_image(qimage)
        self.set_state("Done")

usdcc.app.register_view_panel("my.render", "My Render", MyRenderPanel)
```

`register_view_panel()` takes a `RenderViewPanel` subclass as well as a `ViewPanel` one.
Each panel makes one instance of the class, without arguments.

**Hooks**, all optional:

| Hook | When |
|---|---|
| `setup_problem()` | When the panel is made and when Render is pressed. A string stops Render and is shown |
| `create_toolbar(layout)` | Once, at the start. `layout` is a `QHBoxLayout` on the toolbar, for icon buttons |
| `start()`, `stop()` | Render pressed, Stop pressed |
| `reload()` | Refresh, another stage, and by default an edit |
| `camera_changed(camera)` | The camera moved or another was picked: a `RenderCamera` |
| `size_changed(width, height)` | The image's size changed |
| `stage_edited(resynced, changed)` | Edits, as Sdf.Paths (§3) |
| `stage_changed(stage)` | Another stage, or None. A `reload()` follows when there is one |
| `populate_options_menu(menu)` | The options menu opens or a pinned one refreshes: the renderer's entries, after Update on Edits |
| `settings_schema()` | The renderer's settings, a list of `usdcc.render.setting()` dicts (§9). Asked when the panel is made and when Settings change |
| `settings_changed(values, changed)` | A setting changed: every value by key, and the keys that changed. By default `reload()` |
| `close()` | The panel is going away. Called once |

**Calls:**

| Call | What it does |
|---|---|
| `show_image(qimage)`, `image_size()` | Show an image (copied) as it is, display colors, and the size of the one shown |
| `show_linear_image(qimage)` | Show a float image (`Format_RGBA32FPx4` or `RGBA16FPx4`) of working-space linear values. The panel keeps it and shows it through the view transform, its own (options menu, **View Transform**) or Settings > Color Management's, on a worker thread, and again when either changes ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §6). C++: `showLinearImage()`; `colorView()`, `setColorView()` and the `colorTransformChanged()` signal for a renderer that presents on its own (RTX) |
| `set_state(text)`, `show_message(text)` | The status line's state; a message in place of the image |
| `report_error(message, fatal=False)` | §1 |
| `set_rendering(on)`, `is_rendering()` | Check or uncheck Render without calling `start()`/`stop()`, for a renderer that stopped by itself |
| `set_edit_delay(ms)`, `edit_delay()`, `updates_on_edits()` | §3 |
| `camera()`, `render_size()` | What the image is seen through now, and its size |
| `settings()`, `set_setting(key, value)`, `reset_setting(key)`, `overridden_settings()`, `save_settings_to_stage()`, `load_settings_from_stage()` | The settings' values by key; set one as Render Settings does (ValueError for one that doesn't fit); back to its default; the keys set in this panel; Save to Stage, False when nothing was written; Load from Stage, the attributes it skipped, or None without a prim (§9) |
| `widget`, `stage`, `is_open()` | The panel's content widget, the stage shown, and whether the panel is still there |

- **Exceptions** raised from a hook are logged (`python.exception`).
- **After `close()`** the instance has let go of the panel: `is_open()` is False, `widget` is
  None, and the calls raise RuntimeError. A queued signal arriving late can't reach a panel
  that's gone. Check `is_open()` in a slot that may run then.

## 5. A renderer in C++

A C++ plugin can subclass `RenderViewPanel` directly:

1. Override the hooks: `setupProblem()`, `startRender()`, `stopRender()`, `reload()`,
   `cameraChanged()`, `sizeChanged()`, `stageEdited()` and `closing()`.
2. Call `setRendererName()`, `setSettingsCategory()` and `setEditDelay()`, then end the
   constructor with `finishSetup()`.
3. For settings (§9), override `settingsSchema()` and, to take a change without a reload,
   `settingsChanged()`; read the values with `settingValues()`.
4. Start the destructor with `closePanel()`, which calls `closing()` while the subclass is
   still whole.
5. Implement `duplicate()`, copying `settingOverrides()` with `setSettingOverrides()`.

## 6. How it's built

- **Why hosted, not bound.** `ViewPanel` isn't bound through Shiboken (SCRIPTING.md §8).
  So, as with `ScriptedViewPanel`, the panel is C++ and Python only supplies the renderer.
  `ScriptedRenderViewPanel` forwards each hook to the instance through the bridge functions
  at the end of `ui.py`.
- **The instance's calls** go back through a pybind11 `RenderViewPanelHandle` in
  `_usdcc_app`. It holds a `QPointer`, so it raises once the panel is gone.
- **Images** cross as a PySide `QImage`'s address (`shiboken6.getCppPointer`) and are copied.
  PySide is built against usdcc's own Qt.
- **The widget wrappers.** The instance keeps one Shiboken wrapper of the content widget and
  one of the toolbar layout for the panel's life. When the panel closes they're invalidated
  (`shiboken6.invalidate`), and with them the wrappers of what `findChild()` found in them.
  Two wrong ways were tried:
  - **A fresh wrapper on each use** doesn't work: freeing it invalidates the wrappers of the
    children found through it.
  - **One that is never invalidated** would outlive the widget.
- **Plugin reload:** `rebuildScriptedPanels()` gives an open panel an instance of the new
  class. The old instance is closed first, and its controls leave the toolbar.

## 7. Tests

| Test | What it covers |
|---|---|
| `render_view_panel` (usdcc_ui_tests, [render_view_panel_test.cpp](../../tests/render_view_panel_test.cpp)) | A C++ renderer: 50 panels made and closed; 30 docked by the registry and deleted; sizes from the Resolution choice and resizes; the default camera; a camera prim's field of view and position; the camera list following the stage; edits coming together after the delay, and none with Update on Edits off; images and the status line; a fatal error; a setup problem; Duplicate; `closing()` once |
| `python_render_view_panel` (usdcc_python_tests, [render_view_panel_python_test.cpp](../../tests/render_view_panel_python_test.cpp)) | A Python renderer: 20 panels opened and deleted; its toolbar control; every hook; an image handed back; edits; a fatal error; a plugin reload's rebuild; settings from `settings_schema()`, `settings_changed()`, `save_settings_to_stage()` and its undo, `load_settings_from_stage()`, Duplicate and a session keeping them; and the instance letting go when closed |
| `render_view_panel_settings` (usdcc_ui_tests) | Settings (§9): defaults; values converted to the field's type, and refused out of range, outside the choices or of another kind; `settingsChanged()` only for a change; a new default moving only values left at it; sessions, including a value that no longer fits; the form pinned beside the panel, its ↺ and Reset All; no form for a renderer without settings |
| `render_view_panel_save_to_stage` (usdcc_ui_tests) | Save to Stage (§9): nothing set saves nothing; a prim made when there's none; the values set, of their USD types, and none of the defaults; one undo step, undone and redone; a prim's own values kept unless the panel sets them; the pinned menu's entry; without an undo manager |
| `render_view_panel_roles` (usdcc_ui_tests) | Roles (§9): Save writes the role's attribute in its units (minutes as seconds), not for a field without one; another renderer's panel loads it; its own attribute first; a role value out of its range skipped and named |
| `render_view_panel_load_from_stage` (usdcc_ui_tests) | Load from Stage (§9): none without a prim; values converted to the fields' types; fields the prim doesn't set back to their defaults; unlisted keys kept, other attributes not taken; one `settingsChanged()`; the stage and history unchanged; Save then Load giving the same values; a value out of range skipped and named; the pinned entry, and off without a prim |
| `vray_render_plugin` (usdcc_python_tests) | The V-Ray plugin on the panel, with its fake renderer, the viewport's camera included (VRAY_RENDER.md §7) |

- **Delete a docked panel the way File > Close Stage does: `deleteDockWidget()`.** A plain
  `delete` leaves the dock manager holding it, and the next panel opened reads freed memory.
  The tests used to do that and got away with it only while one panel came after.
- **Make a `UiScaleController` for a panel test's lifetime,** as the other panel tests do.
  Without one, `scale_controller_test` fails when it runs later in the same process.

## 8. Limits

- **Time:** no longer a limit. Cameras and edits were at the default time until
  [ANIMATION.md](ANIMATION.md) phase 5; since then they are at the stage's time
  (`renderTime()`), which the panel hands its renderer (§6.6 there).
- **One image:** the panel shows one RGBA image. AOVs, tiles in progress, and HDR or
  exposure controls are the renderer's for now.
- **Hiding the tab** stops rendering but keeps the renderer's process. Only deleting the panel
  calls `close()`.

## 9. Render settings

A renderer lists its settings the way final renderers do ([FINAL_RENDER.md](FINAL_RENDER.md)
§6.1): Python returns `usdcc.render.setting()` dicts from `settings_schema()`, C++ returns
`RenderSettingField`s from `settingsSchema()`. The panel then does the rest, the same for every
renderer:

- **The form.** The options menu's Render Settings shows a row for each, by group: a check box,
  a number, a choice, a text or a color. A row set in this panel has a bold label and an
  enabled ↺, which goes back to the default. Reset All resets them all. It is the same form as
  the Render Settings panel's Renderer tab (`usdcc::render::RenderSettingsForm`), which shows a
  group as a collapsible section where this menu has a heading
  ([RENDERER_HINTS.md](RENDERER_HINTS.md) §4). A row's label has a menu with Copy Value and
  Paste Value, which converts what was copied to the field's type, within its range and
  choices ([VALUE_CLIPBOARD.md](VALUE_CLIPBOARD.md) §6).
- **Values.** Keyed by the field's `key` (`rendererKey`; the attribute when there is none). A
  value is the panel's own, else the field's default. A value is converted to the field's type,
  and one that doesn't fit is refused: a fraction for an int, a number out of range, a choice
  not listed, a number for a bool.
- **Defaults from Settings.** The schema is asked again when Settings change. A renderer may
  take a default from Settings (RTX does: Settings > RTX). A value left at its default moves
  with it; a value set in the panel doesn't.
- **Telling the renderer.** `settings_changed(values, changed)` (C++: `settingsChanged()`)
  follows each change: all the values, and the keys that changed. It isn't called when nothing
  changed. By default it calls `reload()`. A renderer that can take a value while it renders
  (V-Ray) overrides it.
- **Kept.** Sessions keep the values set, as `{"renderSettings": {key: value}}` in the panel's
  state; a color is `[r, g, b]`. Duplicate copies them. A value of a key the renderer no longer
  lists is kept for the next save. One that no longer fits its field is dropped.
- **Per panel.** Two panels on one stage can differ. Nothing is written to the stage until
  Save to Stage.
- **Save to Stage** (Render Settings, below Reset All; Python `save_settings_to_stage()`, C++
  `saveSettingsToStage()`) writes the values set in this panel, the bold ones, onto the stage's
  RenderSettings prim: the one its `renderSettingsPrimPath` names, else the first
  ([FINAL_RENDER.md](FINAL_RENDER.md) §2.1). A stage without one gets one, as the Render
  Settings panel's New makes it. Each value is the field's attribute, so a final render with the
  same renderer reads it, and the Render Settings panel shows it.
  - **What it leaves alone:** attributes of the fields left at their default, and any others on
    the prim. A value set on the prim, by the Render Settings panel say, stays unless this panel
    sets that field.
  - **One undo step**, in the stage's edit target ("Save V-Ray Settings to Stage"). A value that
    can't be written undoes the rest and shows an error. The panel is given the app's undo
    history (`setUndoManager()`): RTX from the plugin host, Python panels from the app; without
    one the edit isn't undoable.
  - **Defaults aren't the same everywhere:** a panel's defaults are interactive ones, a final
    renderer's can differ (V-Ray's noise threshold is 0.001 in the panel and 0.01 in a final
    render). Only what's set is saved, so the final render keeps its own default for the rest.
    Set a value in the panel to carry it over.
  - **It is an edit of the stage:** with Update on Edits on, the panel renders again after it.
- **Load from Stage** (Render Settings, above Save to Stage; Python `load_settings_from_stage()`,
  C++ `loadSettingsFromStage()`) goes the other way: the panel's values become the prim's, from
  the same prim. It's off when the stage has none.
  - A field the prim has a value for takes it, converted to the field's type (a `double` for a
    float field, a token for a choice). A field the prim doesn't set goes back to its default, so
    the panel shows what the stage says: Save then Load gives the same values back.
  - A prim value that doesn't fit its field (out of range, not one of the choices, another kind)
    is skipped: its field goes back to the default, and the status line names it.
  - Values the panel has for keys the renderer no longer lists are kept, as for a session.
  - The stage and its undo history don't change; the renderer gets one `settings_changed()` for
    what moved. Reset All and ↺ still go back to the defaults; what the panel had before isn't
    kept.

| Renderer | Settings |
|---|---|
| V-Ray | Engine; noise threshold, max samples, max time; GI, GI depth ([VRAY_RENDER.md](VRAY_RENDER.md) §5.1) |
| RTX | Mode; Real-Time / Minimal frames, Path Tracing samples; matching Storm's lights, its multiplier; RTX Tonemap ([RTX_RENDER.md](RTX_RENDER.md)) |

- **Roles** ([FINAL_RENDER.md](FINAL_RENDER.md) §2.2): a field can say other renderers have it too
  (samples, noise threshold, ray depth, time limit). Save to Stage then writes the role's
  attribute as well (`usdcc:render:samples`), and Load from Stage takes it for a field whose own
  attribute the prim doesn't set. So the samples saved from one renderer's panel are what
  another's loads.

