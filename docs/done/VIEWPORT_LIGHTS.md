# Viewport Lights

A UsdLux light has no geometry, so Hydra draws nothing for it: before this, a light
couldn't be seen in the viewport, a click couldn't select it, and Fit to View said a distant
or dome light "has no bounds". Now the viewport draws every light of the stage as a
wireframe built from the light's own attributes, a click on its lines selects it, and Fit
to View frames it.

Written against OpenUSD 26.08's UsdLux.

## 1. What is drawn

A light shines along its own -Z. A shape with a size is built in the light's own frame and
put through its local-to-world transform, so scale and shear show. A light with no size of
its own is a **symbol**: about 28 pixels across half of it (at 100% UI scale) wherever it
is and however far, turned as the light is turned.

| Prim | Drawn as | Attributes |
|---|---|---|
| `DistantLight` | Symbol: a sun's circle, an arrow along -Z and four rays beside it. The rays part by half of `inputs:angle`: parallel for the sun's 0.53°, a visible spread for a soft one | `inputs:angle` |
| `SphereLight` | A ball: three circles of its radius and its outline as the eye sees it, so it reads as round from any side. With `treatAsPoint`, or no radius: the point symbol, a ring facing the eye with eight rays round it | `inputs:radius`, `treatAsPoint` |
| `DiskLight` | A circle in XY, a cross through its middle, an arrow along -Z | `inputs:radius` |
| `RectLight` | A rectangle in XY with its diagonals, an arrow along -Z, and a tick on its +Y edge: the top of its texture | `inputs:width`, `inputs:height` |
| `CylinderLight` | Along X: a circle at each end and four lines between them. With `treatAsLine`, or no radius: one line | `inputs:length`, `inputs:radius`, `treatAsLine` |
| `DomeLight`, `DomeLight_1` | Symbol at its origin: half a dome (its rim and two arcs over the top) with a tick out along its pole, so turning the dome shows. The pole is the light's Y; `DomeLight_1`'s `poleAxis` makes it the stage's up axis (`scene`), Y or Z. Selected, it also shows a half dome of its `guideRadius` | `guideRadius`, `poleAxis` |
| `PortalLight` | A rectangle within a rectangle, an arrow along -Z | `inputs:width`, `inputs:height` |
| `GeometryLight`, `PluginLight`, any other prim with `UsdLuxLightAPI` that isn't geometry | The point symbol | |
| A mesh or volume with `MeshLightAPI` / `VolumeLightAPI` | Nothing: Hydra draws the mesh or volume itself | |

On any of them:

- **A spot's cone** (`UsdLuxShapingAPI`): with `inputs:shaping:cone:angle` below 90, four
  lines from the light out to a circle, that many degrees off -Z, and with
  `inputs:shaping:cone:softness` a second circle where the falloff begins
  (`angle × (1 − softness)`). The cone's side is three times the light's own size, or three
  symbols for a point. The attribute counts whether or not the API is applied.
- **Color**: `inputs:color`, times the color of `inputs:colorTemperature` when
  `inputs:enableColorTemperature` is on, scaled so its brightest channel is 1. A color that
  wouldn't show on the viewport's background is moved towards white, or black on a light
  background.
- **Off**: a light with `inputs:intensity` 0, or a black color, is drawn at 35% opacity.
- **Selected** (it, or a prim above it): in the selection's color, a little thicker.

Not drawn: invisible lights, inactive and unloaded prims, lights whose purpose the viewport
doesn't show (Purposes in its options menu), and lights in the Material Editor's preview.
Lights inside instances are drawn.

## 2. Behind geometry

Three passes, after the grid:

1. The lights that aren't selected, depth-tested against what Hydra drew, as the grid is:
   geometry in front of a light hides it.
2. The same lines again without the depth test, at 20% opacity: a light inside a lamp or
   behind a wall still shows faintly, so it can be found.
3. The selected lights without the depth test: over everything.

The lines are 1.5 pixels wide at 100% UI scale.

## 3. Clicking a light

Hydra's pick (`TestIntersection`) can't hit a light. `HydraViewportWindow::pickPrim()` asks
Hydra first and then `pickLight()`: the light with a line within 5 pixels of the cursor,
the nearest to the eye of those. The light is picked when Hydra hit nothing, or when the
light's line is nearer than what Hydra hit. Geometry in front of a light is picked instead
of it, as it hides it; the faint copy through geometry can't be clicked.

Everything that picks goes through `pickPrim()`: the Select tool, the transform tools and
the HUD's prim under the cursor all work on lights.

## 4. Fit to View

`measuredBounds()` already has a box for the lights that have an extent (sphere, disk, rect,
cylinder, portal). For a selection, `lightBounds()` adds each selected light's shape, and
for a symbol a box half a metre each way round it (by the stage's `metersPerUnit`), so a
selected distant or dome light is framed instead of "has no bounds". Fit to the whole stage
doesn't count the symbols: a dome light at the origin shouldn't pull the frame.

## 5. The option

**Light Gizmos**, in a viewport's options menu under Lights and in its Display... dialog
(Light gizmos), has three states:

- **Off**: no light is drawn.
- **Selected Only**: a light is drawn only while it, or a prim above it, is selected; then
  in the selection's color, as any selected light. Pick it in the Outliner to see it.
- **On** (the default): every light.

Only what is drawn can be clicked, and Fit to View frames a selected light in Selected Only
and On. Cameras have the same three ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §11).

**Holding G** in a viewport shows every light and camera gizmo in every viewport, whatever
each one's two options say, until it's let go: to find one that is Off or Selected Only, and
click it. The viewport it's pressed in needs the keyboard (click into it first), and that
viewport losing the keyboard or closing ends the hold everywhere. The key is
Settings > Shortcuts > Viewport > Show all gizmos (hold) (`Shortcuts/viewport.showAllGizmos`):
one key and its modifiers; its release alone ends it; set to nothing, no key does it.

Like the other display options ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §4):
`DisplayOptions::lightGizmos` (`GizmoDisplay`), a per-viewport override saved in sessions as
`"lightGizmos"` (`"off"`, `"selected"` or `"on"`) and copied by Duplicate, and a default in
Settings > Viewport > Lights (`Viewport/lightGizmos`: Off, Selected Only, On).

It is separate from Scene Lights, which is whether the stage's lights light the frame: the
gizmos are drawn either way, and with any renderer.

## 6. How it's built

- **`light_gizmos.h`** (`usdcc_usd_ui`, no Qt, no GL):
  - `describeLight()` / `collectLights()` read a light into a `LightDesc`: its shape, sizes,
    color, cone and transform at a time. No camera in it.
  - `buildLightGizmos()` turns the descriptions into world-space lines (`PrimGizmo`, the
    tools' `GizmoGeometry`) for a `GizmoView`.
  - `lightBounds()` is Fit to View's box.
  - `LightGizmos` keeps a stage's descriptions between frames.
- **`viewport_gizmos.h`**: what the lights share with the cameras
  ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §11).
  - `GizmoView`: the view and projection, the viewport's size in pixels, the symbol size,
    the selection and its color, the background. `worldPerPixel()` sizes the symbols, in a
    perspective and an orthographic view.
  - `pickGizmo()` projects the lines and finds the one under the cursor.
  - `PrimDescCache`: which prims count is found again (a traversal of the stage) only when
    `UsdNotice::ObjectsChanged` has resynced paths; what they say is read again after any
    change and at another time. The lines are built every frame: they are few, and the
    symbols depend on the camera.
- **`wire_shapes.h`**: the line, arc and circle helper, shared with the collider overlay.
- **`HydraViewportWindow`**: `primGizmos()` builds the lights' and the cameras' for a view,
  `drawPrimGizmos()` draws the three passes through `ViewportOverlayRenderer`, `pickPrim()`
  picks. `endOverlayBatch()` is the GL state the grid, these and the tools' gizmos share.
- **`ViewportViewPanel::fitNow()`** unions `lightBounds()` into the selection's bounds.

## 7. Left out

- **Light filters** (`LightFilter`, `PluginLightFilter`): not lights; nothing is drawn.
- **IES profiles** (`inputs:shaping:ies:file`) and `inputs:shaping:focus`: the cone is drawn,
  not the profile's shape.
- **Textures**: a rect light's or a dome's map isn't shown on its gizmo. A dome's map is
  drawn behind the stage by Dome Light Textures.
- **A portal's dome** (`DomeLight`'s `portals`): no line between them.
- **Dragging a handle** to change a radius, a size or a cone: the gizmos are drawn and
  clicked, not edited. The Move, Rotate and Scale tools work on a selected light.

## 8. Tests

`tests/viewport_lights_test.cpp` (`usdcc_tests`): each kind of light described from a
stage with one of each, and those left out; the lines of the shapes and the symbols, the
symbols' size from two distances and in an orthographic view, the cone, off, selected and a
light background; a click on a line, beside one, on two at once, behind the eye, in both
projections; the bounds; the cache after an edit, at another time, with prims added, hidden
and removed. `tests/viewport_display_test.cpp` has the option's setting, session JSON, menu
entry and dialog row.

**Checked in the app** (macOS, Storm, from the viewport's own pictures, `Viewport.grab()`), on
a stage with a distant, dome, sphere, point, rect, disk, cylinder, line, spot and portal
light, a ground and a wall:

- Every shape and symbol, through a perspective and an orthographic stage camera; the
  symbols the same size in both and from nearer.
- Width, cone angle and radius edited: the shapes follow.
- A rect light behind the wall: faint through it; selected, in the selection's color on top.
- A click on the spot's cone selects the spot, on the dome's symbol the dome, on empty space
  nothing, and where the hidden light is behind the wall, the wall.
- Fit to View on the selected distant light frames it.
- Light gizmos Off: none drawn.
- Embree: the same gizmos, hidden and faint behind the wall as with Storm.

Not looked at in the app: the Material Editor's preview (no gizmos by the code), a light
viewport background, lights inside instances, and a drag with the Move tool on a light
picked by a click.
