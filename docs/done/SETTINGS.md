# Settings

usdcc's preferences: one registry of typed, described settings that the app's C++ code,
Python scripts and the Settings dialog (Edit > Settings…, `Ctrl+,`) all read and write.
Part of M10 (docs/PLAN.md §7).

## 1. Preferences and UI state

`usdcc.ini` (in the app config folder, `%LOCALAPPDATA%\usdcc_config` on Windows) holds two kinds
of values:

- **Preferences** are choices the user makes on purpose: the accent color, the UI
  scale, which key picks the Move tool. They live in the registry (§2) and appear in the
  dialog.
- **UI state** is what the app remembers about how it was left: the dock layout, window
  geometry, splitter positions, a panel's filters, dialog sizes. Panels keep writing it
  directly with `usdcc::ui::appSettings()`, and it doesn't belong in the dialog.

Both kinds sit in the same file. A preference's key is its INI `group/name`.

## 2. The registry: `usdcc::core::Settings`

`usdcc/core/settings.h`, in `usdcc_core`. It is Qt-free, like the rest of that library,
and lives in its shared library, so the exe and the Python modules see one instance:
`Settings::instance()`.

**Definitions.** A setting is defined once with a `SettingDefinition`:

| Field | Meaning |
|---|---|
| `key` | `"Group/name"`: also where it is saved (`Appearance/accentColor`, `Shortcuts/tools.move`) |
| `category` | Its page in the dialog: `Appearance`, `Viewport`, `Tools`, `Shortcuts`, `Navigation` ([NAVIGATION.md](NAVIGATION.md)), `Python`, `USD` (docs/done/USD_RUNTIME.md §3), or a plugin's own |
| `group` | A heading on that page (`Theme`, `Interface`, `Tools`) |
| `label`, `description` | What the dialog shows |
| `type` | `Bool`, `Int`, `Float`, `String`, `Choice`, `Color` (`"#rrggbb"`), `Shortcut` (`QKeySequence` portable text such as `"W"` or `"Ctrl+Shift+S"`; `""` for none), `Folder` (a path; `""` for none), `FolderList` (paths separated by `;`, in order; `""` for none), `Action` (a button; the default value is its text, nothing is stored, and the definition's `action` runs on a click: Settings > Assets > Clear Cache), `MouseBinding` (a mouse button with modifiers, `"Alt+Left"` or `"Shift+Middle"`, as `usdcc/core/mouse_binding.h` writes it; `""` for none: Settings > Navigation) |
| `defaultValue` | A `SettingValue`: `std::variant<bool, int, double, std::string>` |
| `minimum`, `maximum` | An Int or Float range, used when `maximum > minimum` |
| `choices` | A Choice setting's values |
| `fixedFolders` | A FolderList's folders that are always used: listed greyed before the value's (or after, with `after`), with a label, not part of the value and not removable (Settings > Plugins > Plugin folders) |
| `appliesAtNextStart` | A change is saved at once but used from the next start. The dialog says so while the value differs from the one the session started with |
| `hidden` | A setting something else edits: stored, locked by a studio config and read by scripts as any other, but with no row in the dialog (nor a group or a page for hidden settings only), and *Reset Page to Defaults* leaves it. The relays of Settings > Peers, which **Edit Relays...** edits ([PEERS.md](PEERS.md) §14.6) |
| `action` | An Action's `std::function<void()>`, run on the UI thread |
| `status` | An Action's line under its button, for what the action found: a text and its kind (`Note`, `Good`, `Problem`), which colors it; no line for an empty text. Its `lines`, if it has any, are shown in place of the text, one under the other and each colored by its own kind (a relay each). Asked when the row is made and whenever `Settings::statusChanged` fires for the key, which whoever defined the action does (Settings > Peers > Test Relays) |
| `refuses` | Why a value that fits the type is refused all the same, `""` if it isn't: a rule the type can't say. `setValue()` then changes nothing, a stored value falls back to the default, and the dialog shows the reason (a left drag without Alt as a navigation binding) |

**Values.**
- `define()` loads the saved value. If none is saved, or the saved value no longer fits
  the definition, the setting gets its default.
- `setValue()` checks the type, range, choices, color and mouse binding format, and the
  definition's `refuses`. It writes through to the
  backend and fires `changed(key)`. An unchanged value fires nothing.
- `reset()` restores the default and removes the key from the file, so a later change of
  the default in code applies.
- Defining a key again replaces its description and keeps its value.
- `reorder(keys)` puts settings that are defined in another order among themselves, which is the
  order the dialog shows them in: a renderer's, when Group settings changes
  ([RENDERER_HINTS.md](RENDERER_HINTS.md) §4).
- `defined(key)` fires for every definition, which is how the dialog picks up a plugin's
  settings while it is open.
- **A studio config's values** ([STUDIO_CONFIG.md](STUDIO_CONFIG.md) §5) come in through
  `setManaged(locked, defaults)`. A locked setting has that value: `setValue()` and `reset()`
  change nothing, it isn't written to the backend, and its row in the dialog is off and says
  whose it is. A default replaces the definition's own. `isLocked()`, `lockedBy()` and
  `defaultBy()` say which; `managedProblems()` lists the values no setting takes.

**Storage.**
- Where values are stored is a `SettingsBackend`.
- `main.cpp` calls `usdcc::ui::installAppSettings()` before the theme is applied. That
  installs a `QSettingsBackend` on `usdcc.ini`, so every setting defined after that starts
  from its saved value.
- Until then, and in tests, a `MemorySettingsBackend` holds values in memory.
  `tests/test_settings.h` installs a fresh one for each UI test that needs it.

The registry is not thread-safe: use it from the UI thread.

## 3. Using a setting in C++

```cpp
// Once, where the feature lives (theme.cpp, viewport_tool_bars.cpp, ...):
usdcc::core::Settings::instance().define({
    .key = "Viewport/showGrid", .category = "Viewport", .group = "Display",
    .label = "Show grid", .type = usdcc::core::SettingType::Bool, .defaultValue = true});

// Read it where it's needed, and follow changes:
bool grid = usdcc::core::Settings::instance().get<bool>("Viewport/showGrid");
usdcc::ui::onSettingChanged(this, "Viewport/showGrid", [this]() { update(); });
```

`usdcc/ui/app_settings.h` adds the Qt glue:

- `settingColor()` and `settingShortcut()` return a value as a `QColor` or `QKeySequence`.
- `onSettingChanged()` and `onSettingsChanged()` call back for as long as a `QObject`
  lives.
- `bindShortcut(action, key)` keeps a `QAction`'s shortcut equal to a Shortcut setting.

Pass string defaults as `std::string("...")`, not as a bare literal, so the variant can't
take them for a `bool`.

## 4. The settings so far

| Key | Type | Default | Where |
|---|---|---|---|
| `Appearance/theme` | Choice | `usdcc Dark` | `theme.cpp`: System, the built-in themes and your own ([THEMES.md](THEMES.md)) |
| `Appearance/accentColor` | Color | the theme's (`#3d8bfd` in usdcc Dark) | `theme.cpp` |
| `Appearance/uiScale` | Int 80–200 | 100 | `UiScaleController` (also View > UI Scale, Ctrl+Numpad+/-) |
| `Appearance/followCurrentStage.<id>` | Bool | off | `ViewPanelRegistry::add()`, one per panel type (group *Follow Current Stage*): every panel of that type follows the current stage ([WORKSPACES.md](WORKSPACES.md) §3.5.4) |
| `Appearance/dockingArea.<id>` | Choice: Automatic, Center, Left, Right, Top, Bottom | Automatic | `ViewPanelRegistry::add()`, one per panel type (group *New Panels Open At*): where a new panel of that type opens ([WORKSPACES.md](WORKSPACES.md) §7.4) |
| `Shortcuts/tools.select` | Shortcut | `Q` | `ViewportToolBars` |
| `Shortcuts/tools.move` | Shortcut | `W` | `ViewportToolBars` |
| `Shortcuts/tools.rotate` | Shortcut | `E` | `ViewportToolBars` |
| `Shortcuts/tools.scale` | Shortcut | `R` | `ViewportToolBars` |
| `Shortcuts/tools.<id>` | Shortcut | none | `ViewportToolBars`, for each tool a plugin adds ([PLUGINS.md](PLUGINS.md)) |
| `Shortcuts/viewport.fitToView` | Shortcut | `F` | `ViewportViewPanel::addFitToViewAction()`: Fit to View in the active viewport. The key that frames in the curve editor, dope sheet, UV view and Material editor too, while one has the focus ([NAVIGATION.md](NAVIGATION.md) §1) |
| `Shortcuts/viewport.fitAllViews` | Shortcut | `Shift+F` | `ViewportViewPanel::addFitAllViewsAction()`: Fit All Views, every viewport on screen ([WORKSPACES.md](WORKSPACES.md) §3.5.7) |
| `Shortcuts/file.openStage` | Shortcut | `Ctrl+O` | `file_menu.cpp`: File > Open Stage... ([WORKSPACES.md](WORKSPACES.md) §8). `file.openStageWithOptions` went with its menu item on 2026-12-07; a value left in usdcc.ini is ignored |
| `Shortcuts/file.saveStage` | Shortcut | `Ctrl+S` | `bindSaveStageShortcut()` (`main.cpp`): the only open stage saved, else a question which one; the Layers panel and Script Editor keep their own while focused ([LAYER_EDITOR.md](LAYER_EDITOR.md) §5) |
| `Shortcuts/workspace.<id>` | Shortcut | none | `WorkspaceController`: switch to that workspace, one per workspace found ([WORKSPACES.md](WORKSPACES.md) §6) |
| `Shortcuts/viewport.showAllGizmos` | Shortcut | `G` | `HydraViewportWindow`: held down in a viewport, every light and camera gizmo shows in every viewport ([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) §5) |
| `Shortcuts/viewport.toggleHud` | Shortcut | none | `ViewportViewPanel::addToggleHudAction()`: the active viewport's HUD on or off |
| `Navigation/scheme` | Choice: usdcc, Maya, Blender, 3ds Max, Custom | usdcc | `navigation.cpp`: which mouse drags orbit, pan and zoom in every view ([NAVIGATION.md](NAVIGATION.md) §3). A preset writes the five bindings below; changing one makes it Custom |
| `Navigation/view3d.orbit`, `view3d.pan`, `view3d.zoom`, `editor2d.pan`, `editor2d.zoom` | MouseBinding | Alt+Left, Middle, Alt+Right, Middle, Alt+Right | `navigation.cpp`: the bindings in use, for 3D views and for 2D editors. The left button needs Alt, the right one a key |
| `Navigation/zoomSpeed`, `invertZoom`, `zoomToCursor` | Float 0.1–5, Bool, Bool | 1, off, on | `navigation.cpp`: the wheel's and a zoom drag's step and direction; the wheel towards the cursor in 3D views |
| `Navigation/trackpadScroll` | Choice: Zoom, Pan and orbit | Zoom; Pan and orbit on macOS | `navigation.cpp`: what a two-finger scroll does ([NAVIGATION.md](NAVIGATION.md) §4) |
| `Viewport/renderer` | Choice: the Hydra render delegates' display names | Storm's (GL) | `ViewportViewPanel`: the renderer a new viewport starts with; Storm when the one named can't run or its pack has gone. `HD_DEFAULT_RENDERER` (a display name or an id), when it names one, comes before it. Defined once the plugins are registered, so a pack's delegates are choices |
| `Viewport/showGrid` | Bool | on | `ViewportViewPanel`: the ground grid ([VIEWPORT_GRID.md](VIEWPORT_GRID.md)); a viewport can override it, and the next three |
| `Viewport/gridSize`, `gridStep` | Float | 20, 1 | `ViewportViewPanel`: the grid's width and line spacing |
| `Viewport/backgroundColor` | Color | `#1c1c1e` | `ViewportViewPanel`: the Hydra viewport's background |
| `Viewport/selectionStyle` | Choice: Solid, Outline, Wireframe | Outline | `ViewportViewPanel`: how the selection is drawn ([VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md)); a viewport can override it, and the next two |
| `Viewport/selectionColor` | Color | `#ffa600` | `ViewportViewPanel`: the selection's color, in every style |
| `Viewport/hvtOutline` | Bool | off | `ViewportViewPanel`: the Outline style drawn by HVT's outline inside Hydra's frame instead of usdcc's overlay, on Storm; a preview ([HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 3") |
| `Viewport/leadColor` | Color | `#ffd380` | `ViewportViewPanel`: with HVT's outline, the last of two or more selected prims (the lead) in this colour ([HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 4"); a viewport can override it |
| `Viewport/hoverHighlight` | Bool | off | `ViewportViewPanel`: with HVT's outline, the prim a click would select outlined once the cursor rests on it (§6 "Phase 4"); a viewport can override it in a session |
| `Viewport/selectionWidth` | Int 1–8 | 2 | `ViewportViewPanel`: the width of the Outline and Wireframe line around the selection, in pixels at 100% UI scale (Wireframe's edges are always 1 px) |
| `Viewport/complexity` | Choice: Low, Medium, High, Very High | Low | `ViewportViewPanel`: how finely subdivision surfaces are refined ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md)); a viewport can override it, and each one below |
| `Viewport/showGuides`, `showProxy`, `showRender` | Bool | off, on, off | `ViewportViewPanel`: which purposes the viewport draws, picks and frames |
| `Viewport/cullBackfaces` | Bool | off | `ViewportViewPanel`: leave out the back of faces, except double-sided ones |
| `Viewport/ambientOcclusion`, `fxaa` | Bool | off, off | `ViewportViewPanel`: screen-space ambient occlusion in the shaded modes, and FXAA anti-aliasing ([HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 2") |
| `Viewport/sceneLights`, `cameraLight`, `domeLight` | Bool | on, on, off | `ViewportViewPanel`: the stage's own lights, a light at the camera, Hydra's default dome light |
| `Viewport/lightGizmos`, `cameraGizmos` | Choice: Off, Selected Only, On | On, On | `ViewportViewPanel`: the stage's lights and cameras drawn as wireframes a click can select: none, only while selected, or all ([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) §5, [VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §11) |
| `Viewport/hud` | Bool | on | `ViewportViewPanel`: the heads-up display over the viewport ([VIEWPORT_HUD.md](VIEWPORT_HUD.md)); a viewport can override it, and each part below |
| `Viewport/hudCamera`, `hudAxes`, `hudStats`, `hudPerformance`, `hudToolReadout`, `hudRollover` | Bool | on, on, off, on, on, off | `ViewportViewPanel`: the HUD's labels, axis triad, scene counts, frame time, drag readout and prim under the cursor |
| `Viewport/stageSetup` | Choice | Apply | `ViewportViewPanel`: whether the first viewport that shows an opened stage takes the viewport setup the stage names: Apply, Ask or Ignore ([VIEWPORT_IN_STAGE.md](VIEWPORT_IN_STAGE.md) §5) |
| `Viewport/stageSetupOnSave` | Choice | Never | `ViewportViewPanel`: whether saving a stage saves the changes of a viewport to its setup in the stage too: Never, Ask or Always ([VIEWPORT_IN_STAGE.md](VIEWPORT_IN_STAGE.md) §4.2) |
| `Viewport/renderOutsideGate` | Bool | off | `ViewportViewPanel`: the scene around the resolution gate rendered too, darkened, rather than the gate alone ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §4); a viewport can override it |
| `Viewport/capResolution` | Bool | off | `ViewportViewPanel`: a resolution larger than its gate on screen rendered with the gate's pixels, rather than in full and scaled down ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §4); a viewport can override it |
| `Viewport/ffmpegFolder` | Folder | none | `viewport_display.cpp`: the folder with the `ffmpeg` that writes a playblast's videos other than H.264; none for the one found by itself ([VIDEO.md](VIDEO.md) §2) |
| `Color/config` | String, next start | `ocio://default` | `color_management.cpp`: the OCIO config, a file or a built-in URI; the `OCIO` environment variable wins. Its description says what's in use and the working space ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §3.2) |
| `Color/display`, `Color/view` | Choice from the config | its default display; Un-tone-mapped | `color_management.cpp`: the display and view every viewport and render view panel shows with, unless it picks its own view. Defined only once a config has loaded; the view's choices follow the display |
| `Color/pickerSpace` | Choice: Color picking, Through the view | Color picking | `color_management.cpp`: what the attribute editor's color swatches and picker show ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §7) |
| `Renderers/<pluginId>/<key>` | Bool, Int, Float or String | the delegate's | `ViewportViewPanel`: a render delegate's own settings, one group each on Settings > Renderers, defined when a viewport first uses the renderer or the dialog opens ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §7); a viewport can override each |
| `Materials/previewShapePaths`, `previewHdriPaths` | Folders | none | `ShadingPreviewWidget`: where the Material Editor preview's shapes and HDRIs are, before the shipped ones ([MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) §7.3, §7.4) |
| `Materials/previewShape`, `previewHdri` | String | `Standard USD Shader Ball`, `studio_wizja_02_1k` | `ShadingPreviewWidget`: what a new preview starts with, by name |
| `Thumbnails/create` | Choice: never, request, local, always | request | `thumbnail_service.cpp`, on Settings > Assets: which thumbnails usdcc makes by itself, `request` being those of images on this computer or a share, `local` also of models and materials there ([ASSET_BROWSER.md](../in-progress/ASSET_BROWSER.md) §4.6, §16.1) |
| `Thumbnails/clearCache` | Action | | `thumbnail_service.cpp`: the Clear Thumbnail Cache button |
| `Files/recentFilesCount` | Int 0–100 | 10 | `recent_files.cpp`: how many files File > Open Recent lists. The list itself is UI state (`RecentFiles/paths`) |
| `Workspaces/folders` | Folders | none | `WorkspaceLibrary`: folders of workspace files, after your own and before the shipped ones; applies at once ([WORKSPACES.md](WORKSPACES.md) §5). The active workspace is UI state (`Workspaces/current`) |
| `Notifications/position` | Choice | Bottom right | `ToastManager` ([NOTIFICATIONS.md](NOTIFICATIONS.md) §4) |
| `Notifications/duration`, `warningDuration` | Float 1–60 s | 5, 8 | `ToastManager` |
| `Notifications/errorsSticky` | Bool | on | `ToastManager` |
| `Notifications/maxVisible` | Int 1–10 | 5 | `ToastManager` |
| `RtxRender/matchStormLights` | Bool | on | RTX plugin, `rtx_panel.cpp`: render RTX at Storm's brightness by giving its camera unit exposure, and UsdPreviewSurface emission k of its value in the snapshot ([RTX_LIGHT_INTENSITY.md](../in-progress/RTX_LIGHT_INTENSITY.md) §4, §2.6). A change reloads open RTX panels |
| `RtxRender/lightMultiplier` | Float 0.001–1000 | 1 | RTX plugin: the exposure multiplier while matching Storm, 1 being Storm's brightness |
| `Python/userSite` | Bool, next start | off | `PythonRuntime` ([PYTHON_PACKAGES.md](PYTHON_PACKAGES.md) §1) |
| `Python/packagesFolder` | Folder, next start | `%LOCALAPPDATA%\usdcc_config\python-env` | `PluginManager` |
| `Python/extraPackageFolders` | String, next start | none | `PluginManager` |
| `Python/userPackages` | String | none | `PluginManager` |
| `Python/packageIndex` | String | none (PyPI) | `PluginManager` |
| `Python/wheelsFolder` | Folder | none | `PluginManager` |
| `Python/offline` | Bool | off | `PluginManager` |
| `Mcp/enabled`, `Mcp/access`, `Mcp/port` | Bool, Choice, Int 1024–65535 | off, "Read only", 47811 | `mcp_service.cpp`: AI clients on this machine can look at usdcc, whether they can also edit and run Python ("Full"), and where ([MCP.md](../in-progress/MCP.md) §7) |
| `Import/mode` | Choice: Import (convert), Reference the file, Copy into the stage | Import (convert) | `mesh_import_actions.cpp`: what File > Import... does with a glTF, OBJ, PLY or STL file: write it as .usdc with its textures and reference that, reference the file itself, or build its meshes and materials in the layer being edited ([MESH_IMPORT.md](MESH_IMPORT.md) §3) |
| `Import/folderName` | String | `imported` | `mesh_import_actions.cpp`: the folder a conversion goes into, beside the layer being edited, as `<folder>/<file's name>/` |
| `Import/materials` | Choice: Both, Preview surface, MaterialX | Both | `mesh_import_actions.cpp`: which of the plugins' two material networks a conversion keeps ([MESH_IMPORT.md](MESH_IMPORT.md) §6) |
| `Import/emission` | Choice: As the file shows it, Physical (1000 nits) | As the file shows it | `mesh_import_actions.cpp`: for glTF and OBJ, whether a conversion divides the reader's fixed 1000-nit `emission_luminance` back to 1, so Storm shows an emissive texture as the file does ([MESH_IMPORT.md](MESH_IMPORT.md) §6) |
| `Import/fixUnits` | Bool | on | `mesh_import_actions.cpp`: `xformOp:transform:importCorrection` on the new prim when the file's up axis or units differ from the stage's ([MESH_IMPORT.md](MESH_IMPORT.md) §5) |

File > Open Recent builds its list from saved paths without checking whether files
are currently available, so disconnected shares, mapped drives, and network mounts
do not delay the menu. Entries remain selectable; the normal stage-opening flow
reports missing or unreachable files when you choose one. Clear Recent also works
while a listed path is offline.

**Accent color.** `app.qss` and `dock.qss` use three tokens:

| Token | Replaced with |
|---|---|
| `@accent` | the accent color |
| `@accent-rgb` | its `r, g, b`, as in `rgba(@accent-rgb, 25%)` |
| `@accent-hover` | a lighter shade |

- `theme::resolveTokens()` replaces them before UI scaling, and the theme is re-applied
  whenever the setting changes.
- C++ painting reads `theme::accent()` at paint time: the palette, text-view selections,
  the Outliner's ancestor tint and reference badges, the Layers panel's edit target, and
  number-field sliders.
- The Z axis color, the syntax-highlighting colors, the viewport's orange selection and
  the app icon stay as they are.

**Tool shortcuts.**
- They are application-wide shortcuts on the tool rail's actions, so they also work in
  floating panels and with the focus in the viewport's native window.
- Text fields keep their letters: they claim printable keys first.
- Item views such as the Outliner lose type-to-search for those keys.
- The rail's tooltips show the current key.
- Every tool in the rail has one: `Shortcuts/tools.<tool id>` (`usdcc::usd::toolShortcutKey()`).
  It is defined when the rail is built, so a plugin's tool gets a row on the Shortcuts page,
  with no key until one is set.
- Fit to View (`Shortcuts/viewport.fitToView`) works the same way: one application-wide action
  on the main window, for the active viewport.

## 5. The dialog

`usdcc::ui::SettingsDialog` (`settings_dialog.h`) opens from Edit > Settings…, one instance
at a time.

**Layout.**
- Categories are listed on the left as a tree, under headings that can't be picked
  (`SettingsDialog::headingOf()`):

  | Heading | Categories, in order |
  |---|---|
  | General | Appearance, Files, Shortcuts, Navigation, Notifications, Updates |
  | Viewport & Rendering | Viewport, Materials, Color Management, Renderers, Final Render, RTX, Physics, Audio |
  | Pipeline | Tools, Validation, Assets, USD, Python, Plugins, AI |
  | Collaboration | Peers |
  | Other | any other category (a plugin's), alphabetically |

  Only categories with settings are listed, and only headings over one of them.
- A category with three or more groups lists them under it: picking one scrolls the
  page to that group's heading, and scrolling the page picks the group at the top. A
  page of one or two groups is short enough without them.
- Only the category shown lists its groups: picking another category unfolds it and
  folds the rest, so the tree stays about one row per category.
- **Search.** The field above the tree (Escape clears it, then closes the dialog) shows only the settings whose label, key, description, group or
  category contain every word typed, ignoring case. The tree keeps the categories and
  groups with a match, unfolded, and the headings over them; a page keeps its matching
  rows, and their groups open even if folded. The page shown stays if it still has a
  match, otherwise the first that has one is shown; with no match at all, the dialog
  says so. `showCategory()` clears a search that hides the page asked for.
- The page has no title of its own: the tree already shows which one it is.
- Every page is generated from the definitions: a section per group and a row per
  setting. A row holds the label, an editor for the type, the description, and a Reset
  button that shows while the value isn't the default.
- A group's section folds from its title bar, like the attribute editor's sections
  (`usdcc::ui::CategorySection`), and its bar is a shade lighter than the page. Folded
  groups are UI state (`SettingsDialog/collapsed/<category>/<group>`), so they stay
  folded the next time the dialog opens. Picking a folded group in the tree unfolds it.
- Categories without settings get no page.

**Editors.**

| Type | Editor |
|---|---|
| Bool | check box |
| Int / Float | spin box |
| Choice | combo box |
| String | line edit |
| Folder | line edit with a Browse button |
| Color | swatch button that opens Qt's color dialog |
| Shortcut | one-chord key sequence editor with a clear button |
| Action | push button, with no Reset; a line under it for its `status`, if it has one |

- The color follows the picker while it is open, at most every 100 ms. Cancel restores
  the old color.
- A Shortcut row flags a key that another shortcut already uses.

**Behavior.**
- Changes apply and save immediately. There is no OK or Cancel.
- Enter only commits the field it's typed in. It never closes the dialog, because there
  is no default button. Escape and Close do close it.
- Editors follow changes made elsewhere: the View menu, or Python.
- *Reset Page to Defaults* resets the shown category.

## 6. Python: `usdcc.settings`

The functions are bound in `_usdcc_app` (`app_module.cpp`) and wrapped by
`src/python/usdcc/settings.py`:

```python
import usdcc.settings as settings
settings.get("Appearance/accentColor")             # '#3d8bfd'
settings.set("Appearance/accentColor", "#e5484d")  # applies and saves at once
settings.reset("Appearance/accentColor")
settings.keys("Shortcuts"), settings.categories(), settings.info("Shortcuts/tools.move")

settings.define("MyPlugin/autoSave", "bool", True, label="Save automatically",
                category="My Plugin", description="Save after every edit.")
```

- `set()` raises `ValueError` for a value that doesn't fit, `KeyError` for an unknown
  key, and `PermissionError` for a setting a studio config locks
  ([STUDIO_CONFIG.md](STUDIO_CONFIG.md) §5). `info()` has `locked`, `locked_by` and `default_by`, and `hidden` for a setting
  without a row in the dialog.
- `define()` takes the type as a string: `bool`, `int`, `float`, `string`, `choice`,
  `color`, `shortcut`, `folder` or `folders` (not `action`, which only C++ defines). It also takes `minimum`/`maximum` (give both), `choices`
  and `applies_at_next_start`.
- A defined setting gets a row in the dialog, on a page of its own category.
- `show(category="")` opens the dialog, on that category's page if given (the V-Ray
  Render panel's Settings… button, [VRAY_RENDER.md](VRAY_RENDER.md) §5).
- Not yet: change callbacks into Python. Poll with `get()` where it matters.

## 7. Tests

| Suite | File | Covers |
|---|---|---|
| `usdcc_tests` | `settings_test.cpp` | values, type and range checks, definitions, backends, a hidden setting |
| `usdcc_ui_tests` | `settings_ui_test.cpp` | the INI round trip (a JSON list too), the accent reaching stylesheets and palette, the dialog's pages and editors, no row for a hidden setting, the tool shortcuts with real key presses (and a text field keeping its letter) |
| `usdcc_python_tests` | `python_app_test.cpp`, `python_settings` | the Python module |
