# Feature Gaps

What usdcc lacks next to Houdini, Maya and Blender, and which OpenUSD features it supports
only thinly. Written 2026-11-29.

usdcc's gaps are in everyday scene-building basics and in a handful of OpenUSD features that
only show up as raw attributes. It is already strong where the big DCCs are weak on USD:
layers, composition arcs, variants, schemas, validation, splines and renderers.

## 1. How this was checked

By searching the sources for each feature's names and USD APIs, against the OpenUSD 26.08
install the app builds with. The app was not run, so a feature under a name that was not
searched for could be missed. Check an entry against the code before planning it.

## 2. Features from Houdini, Maya and Blender

Eight features are missing that users of those apps expect, in the order to add them.

| # | Feature | What usdcc has today | What is missing |
|---|---------|----------------------|-----------------|
| 1 | Transforming several prims at once | The Move, Rotate and Scale tools work on exactly one selected prim (`ctx.selection.size() != 1` in [transform_gizmo_tool.cpp](../src/cpp/tools/src/transform_gizmo_tool.cpp)) | A gizmo for a multi-selection |
| 2 | Duplicate, Group, Instance, copy and paste of prims | Copy Path only; duplicate exists for shader nodes and variants | The same actions for prims |
| 3 | Absolute snapping | Relative increments while dragging | Snap to grid, vertex, surface or another prim's pivot |
| 4 | Drag an asset into the viewport or outliner | An asset picker ([ASSET_PICKER.md](in-progress/ASSET_PICKER.md)) and asset servers; the only drop handler is in the Sessions dialog | Dropping a file to reference or payload it, and an asset browser with thumbnails |
| 5 | Autosave and crash recovery | Neither was found | Timed saves and a recovery offer at the next start |
| 6 | Command palette | Menus and shortcuts | Search every action by name |
| 7 | Light list or light mixer | Light gizmos ([VIEWPORT_LIGHTS.md](done/VIEWPORT_LIGHTS.md)) and the Attribute Editor, one light at a time | One table of every light with intensity, colour, exposure, solo and mute |
| 8 | Scatter and instancer authoring | PointInstancer positions drawn as an overlay | Creating and editing a PointInstancer |

Not recommended: Houdini's node graph, sculpting and rigging. Each is large and sits outside
the app's layer-first design.

## 3. OpenUSD features with thin support

Eleven OpenUSD features have no support or only raw attributes. Five of them are not used at
all.

| Feature | What usdcc has today | What is missing |
|---------|----------------------|-----------------|
| Variable expressions (`expressionVariables`) | Nothing | An editor for the stage's variables, the evaluated result shown for references, sublayers and variant selections, and session-layer overrides |
| Collections and path expressions | A text field for `membershipExpression` that checks it parses | A collections editor: includes and excludes, a live list of matched prims, Select Members |
| Light linking and collection-based material binding | Raw relationships and attributes | Dedicated UI; both depend on the collections editor |
| OpenExec | In the 26.08 install (`exec`, `execUsd`, `execGeom`, `execIr`) but unused; its rigging prims are hidden from the Create menu | Any use of computed values |
| Value clips | Nothing | Viewing and authoring clip sets, and showing them on the timeline |
| UsdSkel | Read only for primvars | Skeleton overlay, joint selection, joint animation in the Curve Editor |
| PointInstancer | Position crosses in the viewport overlay | Picking single instances, prototypes, `invisibleIds`, authoring |
| Model draw modes (cards, bounds) | Only the viewport's own shading modes | Per-prim draw mode UI, and a population mask when opening a stage |
| `UsdGeomVisibilityAPI`, `UsdSemantics` | Nothing | Per-purpose visibility, labels |
| `UsdRenderPass` | Made, edited, rendered and shown in the viewport ([RENDER_PASSES.md](in-progress/RENDER_PASSES.md)) | `inputPasses` as an order for jobs; saying what a renderer doesn't support |
| USDZ packaging | File > Package Stage... writes a `.usdz` ([STAGE_PACKAGE.md](in-progress/STAGE_PACKAGE.md) §10) | The Apple (AR Quick Look) kind; saving a `.usdz` that was edited |
| Hydra scene indices | Used internally | A scene index browser for debugging, like usdview's |

Open question: which computations OpenExec exposes in 26.08 was not checked. A small first
step would be showing computed transforms and extents in the Attribute Editor.

## 4. Already well covered

These need no work now; the sources use the OpenUSD API for each.

- Relocates, and namespace editing for rename, reparent and delete
- Ts splines in the Curve Editor and Dope Sheet ([ANIMATION.md](done/ANIMATION.md))
- Layer muting and layer offsets ([LAYER_EDITOR.md](done/LAYER_EDITOR.md))
- UsdValidation, with profiles and fixes ([VALIDATION.md](in-progress/VALIDATION.md))
- Array edits and attribute limits in the property editors
- Payload load and unload, and the instanceable flag

## 5. Recommendation

Build the collections editor first on the OpenUSD side, and features 1 to 3 first on the DCC
side.

- **Collections editor.** Light linking, collection-based material binding and render passes
  all build on it.
- **Multi-prim transforms, duplicate and group, absolute snapping.** These are what a Maya or
  Blender user tries in the first minute.
- **Variable expressions.** A small editor with a large effect on shot and asset switching; a
  good second OpenUSD step.
- **OpenExec.** Keep the first step small until the 26.08 computations are checked.
