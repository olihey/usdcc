# Viewport Camera

Status: **all four phases done**: looking through and Detach, the resolution gate and safe frames, render scale, Drive and Locked. Planned 2026-11-20
against master `566fb99`. §2's navigation default (Detach) is decided; §8 lists what is still
open, with proposed answers. §10 says what was built where, and where it differs from the plan.

A viewport can look through a `UsdGeomCamera` of its stage, not only through its own orbit
camera. Around that: a fixed image size (a **resolution gate**, 1920 × 1080 say) instead of
filling the viewport, a **render scale** (100, 75, 50 or 25 %), and **safe frames** drawn over
the gate.

[VIEWPORT_HUD.md](VIEWPORT_HUD.md) §2.1 left a slot for the camera's name in the HUD, and
[WORKSPACES.md](WORKSPACES.md) §3.5.5 a `"path"` key for a workspace's viewport; this fills both.

## 1. What exists

- **usdcc today**: one camera per viewport, the orbit camera (`HydraViewportWindow`: target,
  distance, yaw, pitch, orthographic size, `CameraView`; `orbit_camera.h`). `currentFrustum()`
  builds its frustum at the window's aspect, and `buildToolContext()` hands the same view and
  projection to the engine (`SetCameraState()`), the grid, the selection overlay, the gizmos and
  picking. The render buffer is always the window's size in device pixels.
- **The Render View panel** ([RENDER_VIEW_PANEL.md](RENDER_VIEW_PANEL.md) §2) already reads camera
  prims (`primRenderCamera()`, `cameraPrims()`) and has a Resolution choice: Fit Panel at full, ½
  or ¼, 1280 × 720 or 1920 × 1080.
- **usdview**: looking through a camera; any navigation switches to the free camera, starting
  where the stage camera was, which stays untouched. A gate mask, conformed with
  `CameraUtilFraming`.
- **Maya**: navigation moves the camera looked through (its transform, undoable); a camera can
  be locked. Resolution gate, film gate, safe action/title.
- **Houdini**: *Lock Camera/Light to View* off by default: navigating jumps to "No cam" and
  leaves the camera; on, it moves the camera. Safe area, mask opacity.
- **Blender**: *Lock Camera to View*, off by default; the same split as Houdini.

## 2. Navigating while looking through a stage camera

Moving a USD camera means authoring opinions: they can land in an unexpected layer, be hidden by
a stronger one, or fight the camera's time samples. A tumble shouldn't do that by accident. So
navigation has three modes, per viewport, and **Detach** is the default.

| Mode | A tumble, pan or dolly | Notes |
|---|---|---|
| **Detach** (default) | Switches to the free orbit camera, starting exactly where the stage camera is; the stage camera is not touched | §2.1 |
| **Drive** | Moves the stage camera: one undo step per drag, at the edit target | §2.2 |
| **Locked** | Does nothing, and neither do Reset Camera, the axis triad and Orthographic; the HUD flashes "Camera locked". A broadcast's watcher can't move it either, without the flash for orbit, pan and zoom | For reviews and broadcasts ([VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md)) |

The mode is in the Camera menu (HUD label and options menu), kept in sessions and copied by
Duplicate. Selecting and gizmo drags work the same in all three: only the camera drags differ.

### 2.1 Detach

- The orbit state is set from the camera's view (§2.3) and the viewport is on Persp again, with
  the camera's field of view and projection. The HUD's camera label reads `Persp ← Cam`.
- **Back to Camera** (Camera menu) looks through it again. While detached, **Reset Camera** does
  the same, rather than going to the default Persp view; Reset Camera a second time does that.
  Duplicate and sessions keep the camera that was left, and following a peer leaves one the same way.
- **Copy View to Camera** puts the stage camera where the free view is: one undo step, at the
  edit target, with the same checks as Drive (§2.2). Then it looks through it again.
- **New Camera from View** (also in Persp, any time) defines a `UsdGeomCamera` at
  `/Cameras/Camera1`, ... with the view's transform, focal length and aperture for its field of
  view, and clipping; undoable; then looks through it.
- Playing the timeline while detached keeps the free view: the stage camera's animation doesn't
  pull it back.

### 2.2 Drive

- A camera drag computes the new orbit pose as now, then writes it to the camera: the
  camera-to-world from §2.3, times the inverse of the parent's world transform at the current
  time, through `UsdGeomXformCommonAPI` (translate, rotate, no change to the op order).
- One undo step per drag, as a gizmo drag is (`UndoManager`), so the edits in between don't each
  become a step.
- **Not available**, with a toast saying why and the mode left on Detach for that drag, when:
  - the camera's transform has time samples (until there's auto-key, [ANIMATION.md](ANIMATION.md));
  - its xform ops aren't compatible with `UsdGeomXformCommonAPI` (a matrix op, say): rewriting a
    camera's op order is not something a tumble should do;
  - the edit target is weaker than an opinion on those ops, so the edit wouldn't show;
  - the camera is an instance proxy, or its layer can't be edited.
- The orbit target is kept by the viewport between drags; it's not authored.

### 2.3 Camera ↔ orbit pose

The orbit camera is target, distance, yaw and pitch. A stage camera is a matrix and lens.

- **Target**: `focusDistance` along the view when the camera has one; else the depth under the
  centre pixel (`drawnDepthAt()`), else the ground (`groundDepthAlongRay()`), else the distance to
  the centre of the stage's bounds along the view.
- **Yaw and pitch**: from the view direction, about the stage's up axis
  (`orbitAnglesLookingFrom()`).
- **Roll**: the orbit camera has none, so a rolled camera would snap level on the first drag.
  `orbitCameraAxes()` gets a `rollDegrees` (default 0), about the view direction: tumbling, panning
  and dollying keep it, Reset Camera and the axis triad set it to 0.
- **Lens**: the vertical field of view at the gate's aspect (§3), the clipping range, and
  orthographic with its aperture as the view's height.
- Round trip: camera → pose → camera gives the same matrix (to a tolerance), for both up axes
  and with roll. That is the main unit test.

## 3. Looking through a camera

- **Picking one**: the HUD's camera label lists Persp and the stage's cameras (`cameraPrims()`),
  as does the options menu's Camera submenu, then Back to Camera, Copy View to Camera, New Camera
  from View, the navigation mode, Fit to View and Reset Camera. The Outliner's context menu on a
  camera prim gets **Look Through** (the active viewport). Python: `Viewport.camera` (a path or
  `None`) and `Viewport.camera_navigation` (`"detach"`, `"drive"`, `"locked"`).
- **Evaluated at the viewport's time**: `UsdGeomCamera::GetCamera(m_time)` each frame it changes,
  so an animated camera plays; the stage's change notices for the camera or an ancestor redraw.
- **One set of matrices**: with a stage camera, `currentFrustum()` comes from its `GfCamera`
  (aperture offsets included), conformed to the gate (§4). `buildToolContext()` passes that on, so
  the engine, grid, selection overlay, gizmos and picking agree, as they do now for the orbit
  camera. The engine gets `SetCameraState()` as now, not `SetCameraPath()`: one path for both
  cameras, and the overlays can't drift from what Hydra draws.
- **Depth of field**: matrices carry no lens, so the stage camera's goes to the engine beside them
  (`stageCameraLens()`, `ViewportHydra::setCameraLens()`): the f-stop and focus distance are laid over
  the frame pass's own camera prim by a scene index (`camera_lens_overlay.h`). Renderers with depth of
  field show it; Storm has none, and the orbit camera has no lens. The overlays stay sharp.
- **Motion blur**: matrices carry no shutter either. The stage camera's, and where the camera goes while
  it is open (its parents' movement included), take the same way (`stageCameraShutter()`,
  `ViewportHydra::setCameraShutter()`). The movement is given relative to the frame's own place, which
  stays the matrices'. The overlay is inserted before HVT's camera, as the earlier scene index wins where
  both say where the camera is. Renderers with motion blur show it; Storm has none, and the orbit camera
  has no shutter. Across a cut between two frames, USD interpolates the camera: a shutter open there blurs
  from one shot into the next, unless it is keyed closed for those frames.
- **Fit to View** in a stage camera: detaches (or drives, in Drive) and frames, as in Persp.
- **The camera's own geometry** isn't drawn (Hydra draws no camera prims in Storm today), so it
  doesn't get in the way of its own view.
- **Gone**: a camera deleted, deactivated or no longer a camera switches the viewport to Persp at
  its last view, with a toast.
- **The render settings' camera**: a viewport given a stage looks through the camera the stage's
  render settings name in `camera` (the `UsdRenderSettings` prim `renderSettingsPrimPath` names,
  else the first one), the camera a final render goes through
  ([FINAL_RENDER.md](FINAL_RENDER.md) §2). It is only where the viewport starts: Persp is one pick
  away, with the orbit camera where it was.
  - **What comes before it**: a session's viewport is restored as it was saved, in Persp too, and
    a viewport a workspace gave a camera (a view, a `"path"`) keeps the workspace's.
  - **Persp as before** when the stage has no render settings, they name no camera, or what they
    name isn't an active camera. No toast: nothing was asked for.
  - **Each time the viewport gets a stage**: a new viewport, another stage picked in its
    dropdown, a view following the current stage. Not when the render settings change later.
  - A `RenderProduct`'s own camera isn't looked at.
- **Sessions and workspaces**: the camera path and mode are in the session JSON
  ([SESSIONS.md](SESSIONS.md) §2.4). A path missing on restore falls back to Persp, with a toast.
  A workspace's `"path"` (a prim path or `"first"`, [WORKSPACES.md](WORKSPACES.md) §3.5.1) is
  read at last; its other keys still apply when the stage has no such camera.

## 4. Resolution gate

| Choice | The image is |
|---|---|
| **Fill Viewport** (default) | The viewport, as now |
| **1280 × 720**, **1920 × 1080**, **2048 × 858**, **3840 × 2160**, **1080 × 1080** | That size, shown as large as fits in the viewport, centred |
| **Custom…** | Width and height, each 16–16384 |
| **Render Settings** | The stage's `UsdRenderSettings` `resolution` (the stage's `renderSettingsPrimPath`, else the first one); only listed when there is one |

- The gate is fitted inside the window, not shown 1:1, but Hydra renders it at **exactly the
  resolution**, larger or smaller than the gate on screen, and the picture is scaled to it. **Cap at
  Screen Size**, in the same menu, renders a larger one at the gate's own pixels
  (`Viewport/capResolution`, §10 "Rendered at the resolution").
- **Outside the gate** nothing is rendered: the background is there, darkened by a mask, opacity
  `Viewport/gateMaskOpacity` (default 0.7; 1 is solid). A thin line marks the gate. With **Render
  Outside the Gate**, in the same menu, the scene is drawn there too (overscan), under the mask
  (`Viewport/renderOutsideGate`, §10 "Only the gate rendered").
- **How**: `UsdImagingGLEngine::SetFraming(CameraUtilFraming)` with the display window as the gate
  and the data window as the whole viewport, `SetOverrideWindowPolicy(CameraUtilFit)`; the
  projection for the overlays from `CameraUtilFraming::ApplyToProjectionMatrix()`. That's what
  usdview does.
- **Camera and gate of different shapes**: the camera's aperture is conformed to the gate with
  the render settings' `aspectRatioConformPolicy` when there are some, else USD's default
  (expand the aperture). The orbit camera keeps its vertical field of view, as now.
- **Fit to View** fits the gate, not the window.
- Picking and the pan rule (`panUnitsPerPixel()`) go by the gate's pixels: the cursor stays on
  what it grabbed.
- The HUD's camera label gets the size: `Cam · 1920 × 1080`.

## 5. Render scale

**100 %** (default), **75 %**, **50 %**, **25 %** of the resolution (§4), or of the device pixels
without one, for slow delegates
(Embree, path tracers) and big screens (three 4K at 125 %).

- Hydra renders into `m_framebuffer` at the scaled size, with the framing scaled to match.
- That image goes to a full-size framebuffer: colour with linear filtering, depth with nearest
  (`glBlitFramebuffer` allows only nearest for depth).
- The grid, the selection overlay and the gizmos then draw into the full-size one at full
  resolution, against the upscaled depth, so lines stay sharp; the HUD after the blit, as now.
- Picking stays at full resolution: it's its own pass.
- `grabFrame()` (session previews) gets the full-size image.
- The HUD's label: `Cam · 1920 × 1080 @ 50 %` (no `@` at 100 %).

This is the riskiest step: the grid's depth test against an upscaled depth, and the selection
overlay's own engine, which renders at the framebuffer's size (`SelectionOverlay::Frame::size`).

## 6. Safe frames

Drawn over the gate (the whole viewport with Fill Viewport), in the HUD's pass so it's never in
`grabFrame()`; thin lines, the HUD's light ink on a dark edge.

| Overlay | Default | Setting |
|---|---|---|
| Action safe | 93 % (SMPTE ST 2046-1) | `Viewport/safeAction`, `Viewport/safeActionPercent` |
| Title safe | 90 % | `Viewport/safeTitle`, `Viewport/safeTitlePercent` |
| Centre cross | off | `Viewport/safeCenter` |
| Aspect guide | off; 2.39, 1.85, 1.78, 1.33, 1 | `Viewport/safeAspect` |

A **Safe Frames ▸** submenu in the options menu, rows in the Display… dialog. The percentages
are of the gate's width and height; a preset menu offers the legacy 90 / 80 as well.

## 7. Settings, overrides, sessions

Like the other display options ([VIEWPORT_GRID.md](VIEWPORT_GRID.md) §3–4): a default in
Settings > Viewport, overridable per viewport (`ViewportDisplayOverrides`), saved in sessions,
copied by Duplicate, in the Display… dialog.

| Key | Type | Default |
|---|---|---|
| `Viewport/resolution` | `"fill"`, `"WxH"`, `"renderSettings"` | `"fill"` |
| `Viewport/renderScale` | 100, 75, 50, 25 | 100 |
| `Viewport/renderOutsideGate` | Bool | off |
| `Viewport/capResolution` | Bool | off |
| `Viewport/gateMaskOpacity` | 0–1 | 0.7 |
| `Viewport/cameraNavigation` | `"detach"`, `"drive"`, `"locked"` | `"detach"` |
| `Viewport/safe*` | §6 | §6 |

The camera path itself is per viewport only: no default.

**Shared with the Render View panel**: the gate and scale math goes in a Qt-free
`usdcc/usd/camera_framing.h` (gate rect for a window and resolution, safe rects, scaled buffer
size, pose ↔ camera from §2.3), and the panel's Resolution choice moves onto it, gaining 75 %.

## 8. Open decisions

1. **Where the resolution comes from.** Proposed: per viewport, Fill Viewport by default, with
   Render Settings as one choice (§4), not taken over automatically when a stage has render
   settings.
2. **Safe frame values.** Proposed: SMPTE 93 / 90 by default, legacy 90 / 80 as a preset.
3. **Roll.** Proposed: add it to the orbit camera (§2.3) rather than levelling on detach.
4. **`SetCameraPath()` for delegates with physical cameras.** Not needed:
   depth of field and motion blur have the lens and the shutter passed on (§3).
5. **Drive on animated cameras.** Proposed: refused until auto-key exists (§2.2). Auto-key
   exists since ([ANIMATION.md](ANIMATION.md) §4.5); Drive still refuses an animated camera.

## 9. Phases

Each ships on its own, as one PR.

| Phase | Contents | Verified |
|---|---|---|
| **1. Look through** | `camera_framing.h` pose ↔ camera with roll; `currentFrustum()` from a stage camera; Detach, Back to Camera, Copy View to Camera, New Camera from View; HUD label and Camera menu, Outliner Look Through, Python; sessions and the workspace `"path"` | Tests: round trip on both up axes with roll; the frustum matches `GfCamera`'s; detach keeps the view; Copy View is one undo step; session restore with a missing camera. In the app: an animated camera plays; a tumble detaches; grid and gizmo line up with the image |
| **2. Gate and safe frames** | Resolution choices, `CameraUtilFraming`, mask, Fit to View in the gate, safe frames, HUD size label; the Render View panel on the same math | Tests: gate rects per window and resolution, safe rects, conform policies. In the app: 1920 × 1080 in tall and wide panels; picking and pan inside the gate |
| **3. Render scale** | Scaled framebuffer, colour and depth up, overlays at full size | Tests: scaled sizes. In the app: 25 % on Storm and Embree, grid and outline sharp and in place, picking exact, frame time down |
| **4. Drive and Locked** | Writing the pose through `UsdGeomXformCommonAPI`, the refusals in §2.2, Locked | Tests: a drag is one undo step; each refusal; parent transforms. In the app: driving a camera under a moved parent |

## 10. What was built

### Phase 1: looking through, Detach (2026-11-20)

| Piece | Where |
|---|---|
| Roll | `orbitCameraAxes(..., rollDegrees)` in `usdcc/usd/orbit_camera.h`; `CameraState::roll` |
| Frustum through a camera, pose ↔ camera | `stageCameraFrustum()`, `orbitPoseFromFrustum()`, `orbitCameraToWorld()`, `cameraSeeingView()` in `usdcc/usd/camera_framing.h` (Qt-free) |
| Reading and setting camera prims | `stageCameraAt()`, `stageCameraPaths()`, `whyNotSetCamera()`, `setCameraFromView()`, `defineCameraFromView()` in `usdcc/usd/stage_camera.h` (Qt-free, undo-agnostic) |
| Looking through, Detach, losing the camera | `HydraViewportWindow::setStageCamera()`, `detachFromStageCamera()`, `stageCameraEdited()`; `currentFrustum()` and `clipping()` take the camera's |
| Menus, Back to / Copy View / New Camera, sessions, workspaces | `ViewportViewPanel::addCameraEntries()` (the HUD's Camera menu and the options menu's Camera submenu), `lookThrough()`, `backToCamera()`, `copyViewToCamera()`, `newCameraFromView()`, `viewportFor()` |
| Outliner | **Look Through** on a camera prim (`populatePrimMenu()`) |
| Python | `usdcc.app.Viewport.camera` (a path or None; settable) |

Tests: `stage_camera_test.cpp` (roll; the fit in wider and taller windows; camera → pose → the
same placement and window on both up axes and three aspects; the pose straight down; an
orthographic camera; a camera set from the view sees it, both projections, four aspects;
setting a camera keeps its ops, scale and order under a moved, turned parent; a matrix op and
no ops; the refusals: animated transform, animated lens, pivot ops; a stronger layer;
defining cameras and their names), `viewport_camera_test.cpp` (looking through, the HUD label,
a parent moving the view, Python's `camera` both ways and its ValueError; Detach keeping the
view and the roll, the HUD's "Persp ← Shot", Reset Camera twice, the triad forgetting the
camera, a deactivated camera; Copy View to Camera as one undo step that undoes, New Camera
from View; sessions, a saved workspace, a workspace's `"first"`). In the app (Storm, 125 %): a
2.39 camera with a 10° roll seen through, the grid lining up; one wheel step leaving it for
"Persp ← Shot" from exactly that view; looking through it again. Not checked in the app: the
menus by hand, Copy View with the real undo stack, an orthographic stage camera, an animated
camera playing.

Where it differs from the plan:

- **Copy View to Camera takes a matrix op too**, not only translate / rotate / scale: a camera
  with one `xformOp:transform` (as many DCCs write) gets the matrix. Other stacks (pivots,
  single-axis rotates, orients) are refused with the reason in the menu entry's tooltip.
- **The camera keeps its own scale** when it's set from the view: it changes nothing it sees.
- **A stronger layer is found after writing**: the edit is checked against what the stage
  makes of it and undone at once when it wouldn't show (`UndoManager::apply()` rolls back).
- **Copy View is offered only after a Detach**, for the camera left; New Camera from View
  only while looking through the orbit camera (through a camera, the view is that camera).
- **Persp, picked while looking through a camera**, goes back to the orbit camera where it
  was, rather than to Persp's default angles; the axis views are as before.
- **Not kept**: which camera the orbit camera detached from (sessions keep the camera looked
  through, the roll and the field of view). A camera renamed or moved in the hierarchy is
  lost (a toast says so), not followed.
- **The orbit target on Detach**: the camera's focus distance, the depth at the centre of the
  frame, the ground, the stage's bounds, then 10 units; a lens shift is dropped (the orbit
  camera is always centred).
- **A scaled camera**: its focus distance, clipping range and orthographic aperture are in its
  own space, so a camera that is scaled, or sits under a scaled parent (a camera rig in
  centimetres in a millimetre stage), has them scaled in the world, as Hydra draws it
  (`stageCameraScale()`). Copy View writes an orthographic aperture back in the camera's own
  space.

### Phase 2: the resolution gate and safe frames (2026-11-22)

| Piece | Where |
|---|---|
| The math | `parseResolution()`, `renderSettingsResolution()`, `gateRect()`, `safeRect()`, `aspectRect()`, `overscanFrustum()` in `usdcc/usd/camera_framing.h` (Qt-free); `ViewRect` (not `FrameRect`: Windows has a function of that name) |
| The gate | `HydraViewportWindow::gateResolution()`, `gate()`; `currentFrustum()` fits the camera to the gate's shape and widens it to the whole window (overscan), so the engine, grid, overlays, gizmos and picking keep one frustum; Fit to View and Detach use the gate's shape |
| Mask, safe frames, label | `HudInput` / `HudLayout` (`viewport_hud.h`): the scene outside the gate darkened (`gateMaskOpacity`) with a thin line round it; action and title safe, an aspect guide (dashed) and a centre cross, in the HUD's pass, drawn with the HUD off too; the camera label gets the size, `Persp · 2048 × 858` |
| Choices | The viewport's options menu: **Resolution** (Fill Viewport, 1280 × 720, 1920 × 1080, 2048 × 858, 3840 × 2160, 1080 × 1080, Render Settings when the stage has some, Custom…) and **Safe Frames** (Action Safe, Title Safe, Centre Cross, Aspect Guide, SMPTE 93 / 90 and Legacy 90 / 80) |
| Settings, overrides, sessions | Settings > Viewport > Camera and Safe Frames (§7's keys); `ViewportDisplayOverrides` (`resolution`, `gateMaskOpacity`, `safeAction`, `safeActionPercent`, `safeTitle`, `safeTitlePercent`, `safeCenter`, `safeAspect`), saved in sessions and copied by Duplicate as the other display options are |

Tests: `viewport_gate_math` (usdcc_tests: parsing, the gate in wide and tall windows, safe and
aspect rects, the gate's corner landing on it in the widened frustum), `viewport_gate_overrides`
(usdcc_ui_tests: JSON, what doesn't fit ignored, the defaults), `viewport_resolution_gate`
(usdcc_python_tests: the gate in a tall viewport, the frustum covering the window, the field of
view spanning the gate). In the app (Storm): 2048 × 858 with action and title safe and the centre
cross, set from Settings, as above.

Where it differs from the plan:

- **No `CameraUtilFraming`**: the frustum is widened past the gate instead (`overscanFrustum()`),
  as `SetCameraState()` already takes any frustum. The same result for the engine, and the
  overlays and picking need nothing new.
- **Safe frames are off by default**, with SMPTE's 93 / 90 % when turned on (§8 question 2).
- **Not in the Display… dialog** yet: the options menu and Settings have them.
- **The Render View panel** keeps its own Resolution choice for now (§7's sharing waits for
  phase 3's render scale).

### Phase 3: render scale (2026-11-22)

| Piece | Where |
|---|---|
| The size | `scaledBufferSize()`, `kRenderScales` (100, 75, 50, 25) in `camera_framing.h` |
| The pass | `HydraViewportWindow::renderNow()`: below 100 % Hydra renders into a framebuffer of its own at the scaled size (`bindHydraFramebuffer()`), then colour is blitted up into the full-size one with linear filtering and depth and stencil with nearest; the grid, selection outline, colliders, peers and gizmos then draw into the full-size one, depth-tested against the scaled-up depth, at full resolution. Hidden Line's two passes use the scaled one. Previews always render at 100 % |
| What else sees it | `grabFrame()` (session previews, broadcasts, a playblast) gets the full-size picture; picking is its own pass, at full size; the HUD's camera label says `Persp @ 25 %` |
| Choices | The options menu's **Render Scale**, Settings > Viewport > Camera > Render scale, the `renderScale` override, saved in sessions |

Tests: `viewport_render_scale_size` (usdcc_tests) and the override's JSON in
`viewport_gate_overrides`. In the app (Storm, 25 %): the scene soft, the grid sharp and still
hidden behind the ground where it should be, with the ground's edge in the grid's depth test
stepped (nearest-filtered depth), as §5 expected. Not checked: Embree, and the frame time it saves.

### Phase 4: Drive and Locked (2026-11-22)

| Piece | Where |
|---|---|
| The mode | `DisplayOptions::cameraNavigation` ("detach", "drive", "locked"); Settings > Viewport > Camera > Through a stage camera; the `cameraNavigation` override, saved in sessions; the Camera menu's **Navigation** submenu; `ViewportViewPanel::setCameraNavigation()` |
| Where navigation starts | `HydraViewportWindow::startNavigation()`: a tumble, pan, wheel step and Fit to View. Detach as before. Locked: nothing moves, `navigationRefused()` (a toast). Drive: the orbit camera takes the camera's pose as Detach finds it, `driveStarted()`, then every move `driveMoved()` before the frame is drawn, and `driveFinished()` on release (a wheel step or Fit to View is one of its own) |
| Writing | The panel: `UndoManager::beginEdit()` on start, `setCameraFromView()` (Copy View's, phase 1) with `orbitViewAsCamera()` on each move, `endEdit()` at the end: one undo step a drag. Its ops keep their order, the parent's transform at the frame shown is taken out |
| Refusals | `whyNotSetCamera()`'s, as Copy View's: an animated transform or lens, ops other than none, one matrix or translate / Euler rotate / scale, an instance proxy, out of the edit target's reach. Then the viewport detaches, with a toast saying why. A stronger layer hiding the edit is found after writing: the drag's edit is cancelled, with a toast |
| Copy View in the gate | `orbitViewAsCamera()`: Copy View and Drive fit the camera to the gate's shape, not to the overscan around it (phase 2) |

Tests: `viewport_drives_and_locks_a_stage_camera` (usdcc_python_tests: Locked leaves the camera and
says so; a wheel step drives it under its moved parent, one undo step, the parent untouched, the
view through it, and undone; an animated camera refused, detached with the reason).

Where it differs from the plan: **Drive on an animated camera** is still refused (§8 question 5),
though keyframing now exists (ANIMATION.md phase 2): keying a camera's ops as it's driven is a
follow-up. Not checked in the app by hand: a mouse drag in Drive.

### The render settings' camera (2026-12-28)

| Piece | Where |
|---|---|
| The camera | `renderSettingsCamera()` in `usdcc/usd/camera_framing.h`, beside `renderSettingsResolution()`: the same prim's `camera` |
| Looking through it | `ViewportViewPanel::onStageChanged()`, for a viewport without a workspace camera. A session's state is restored after it (`restoreSessionState()` sets the orbit camera, which leaves a stage camera, then the session's own), as are Duplicate's and Save As's |

Tests: `viewport_opens_in_the_render_settings_camera` (usdcc_python_tests: the named settings'
camera over the first settings'; a session in Persp and one in another camera restored as saved; a
workspace's top view kept, on the next stage too; a viewport switched to a stage; no settings, no
camera, a cube named as the camera). Not checked in the app.

### Only the gate rendered (2026-12-28)

Hydra renders the gate alone unless a viewport, or the setting, asks for the scene around it:

| Piece | Where |
|---|---|
| The choice | `DisplayOptions::renderOutsideGate`, off by default: Settings > Viewport > Camera, `ViewportDisplayOverrides`, and **Render Outside the Gate** in the Resolution submenu, which is greyed out with Fill Viewport |
| What is rendered | `HydraViewportWindow::renderedPixels()`: the gate on whole pixels (`gatePixels()`), or the window. `croppedFrustum()` is the part of the window's frustum seen there. `currentFrustum()` stays the window's, so the grid, the gizmos and the mouse need no other |
| The frame | Hydra renders into a framebuffer of the gate's size (times the render scale), blitted to where the gate is; the rest has the background |
| Layers, selection overlay | Rendered at the gate's size too, and blended or drawn at an offset (`ViewportLayers::Frame::targetOrigin`, `SelectionOverlay::Frame::origin`) |
| Grid, light and camera gizmos, colliders, plugins' overlays | Clipped to the gate with a scissor. The active tool's gizmo isn't: a handle past the edge can still be dragged |
| Picking | Nothing outside: a click there is one on empty space |
| Playblast | The gate alone (`grabRendered()`), since at the resolution's size (below). `grabFrame()`, for session previews and scripts, is still the window |

Whole pixels matter: with the gate's edge on half a pixel, the gate's own picture is sampled
half a pixel off from the one with the scene around it.

What it saves, measured before it was built, rendering through `UsdImagingGLEngine` on an RTX 4090
at the size of the window and at the gate's: usdcc-render took 23 to 42 % less time per frame and to
finish, the most with a square gate in a wide window; Storm 3 to 38 %, the least in a scene of many
meshes, where the geometry costs more than the pixels.

Tests: `viewport_gate_math` (usdcc_tests: the gate's pixels, a point on the same pixel and at the
same depth in the cropped frustum, perspective and orthographic), `viewport_render_outside_gate`
(usdcc_ui_tests: the setting, the menu, a session), `viewport_resolution_gate` (usdcc_python_tests:
what is rendered, the view unchanged). In the app, on Windows with Storm at 125 %:
`tests/viewport_gate_check.py`, with a square and a 2048 × 858 gate. The gate's picture is the same
with and without the scene around it, for the grid, each selection outline, Hidden Line and a layer, also one alone;
at 50 % render scale up to 4 % of its pixels differ, as other points are sampled. A click
selects in the gate and not around it. Not checked in the app: a path tracer.

### Rendered at the resolution (2026-12-29)

Until then the resolution gave the gate its shape only: 640 × 480 on a 4K screen was rendered with
the 2880 × 2160 pixels it covered.

| Piece | Where |
|---|---|
| The size | `resolutionBufferSize()` in `camera_framing.h`: the gate at exactly the resolution, or with Render Outside the Gate the window at the gate's density, no side past 16384. The render scale is a share of that |
| The cap | `DisplayOptions::capResolution`, off by default: **Cap at Screen Size** in the Resolution submenu, Settings > Viewport > Camera, `ViewportDisplayOverrides`. The HUD says `3840 × 2160 (capped)` while it makes a difference |
| Scaling | `HydraViewportWindow::blitColor()`: linear, and from a mipmap to less than half the size. Depth as before, the nearest. The grid, the outline of `SelectionOverlay` and the gizmos are drawn at the screen's resolution, as with a render scale; an outline drawn by HVT is in the picture, so scaled with it |
| Layers | At the resolution too; a layer's own render scale is a share of it (`ViewportLayers::Frame::fullSize`) |
| Playblast | Pictures of exactly the resolution, whatever the panel's size, the cap and Render Outside the Gate: `setRendersPicture()` draws each frame, overlays included, as if the window were that large, and shows it scaled in the gate. With Fill Viewport it is as large as the viewport. The playblast's dialog says the size. A video is still at most 4096 × 2304 |
| Custom... | A dialog with a width and a height, Tab between them |

Tests: `viewport_resolution_size` (usdcc_tests), `viewport_custom_resolution` (usdcc_ui_tests: the
dialog, its keys, the cap). In the app: `tests/viewport_resolution_check.py`.

## 11. Cameras in the viewport

Hydra draws nothing for a camera, so a camera couldn't be seen in the viewport or clicked,
and Fit to View said it "has no bounds". Now each `UsdGeomCamera` of the stage is drawn as a
wireframe built from its own attributes, the way the lights are
([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md)), in a light blue.

**What is drawn.** A camera looks down its own -Z, its Y up. Its scale is left out, as it
is from what the camera sees.

- **A body**: a small box behind the point it sees from, the same size on the screen
  wherever the camera is.
- **A short frustum** of the camera's own shape, also of one size on the screen: four edges
  from the point it sees from out to a rectangle. The shape is `GfCamera`'s frustum, so it
  follows `focalLength`, `horizontalAperture`, `verticalAperture` and the aperture offsets: a
  long lens is narrow and long, a wide one short and broad. An orthographic camera
  (`projection`) is a box.
- **A triangle** over the rectangle's top edge: which way is up.
- **Selected** (it, or a prim above it), in the selection's color, the frustum is the real
  one instead: a rectangle at the near clipping plane, and the frustum out to
  `focusDistance` with a cross in the middle of that plane. Without a focus distance it goes
  three short lengths out. Never to the far clipping plane, which is usually far beyond the
  scene. An orthographic camera's box is then its real size.

**Not drawn**: the camera the viewport looks through (its frustum would be the view's own
edges), invisible and inactive cameras, cameras whose purpose the viewport doesn't show, and
any in the Material Editor's preview. Cameras inside instances are drawn.

**Behind geometry, clicking, Fit to View**: as the lights
([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) §2–4). Hidden behind geometry with a faint copy
through it, selected on top. A click on a camera's lines selects it, unless geometry is in
front. Fit to View frames a selected camera by half a metre each way round it
(`cameraBounds()`).

**The option**: **Camera Gizmos** in a viewport's options menu and its Display... dialog
(Camera gizmos): Off, Selected Only (a camera only while it, or a prim above it, is
selected) or On, the default. As the lights' ([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) §5):
`DisplayOptions::cameraGizmos`, a per-viewport override saved in sessions as
`"cameraGizmos"`, and Settings > Viewport > Display (`Viewport/cameraGizmos`). Holding G
in a viewport shows them all in every viewport, the lights too, until it's let go
([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) §5).

**How it's built**: `camera_gizmos.h` (`usdcc_usd_ui`, no Qt, no GL) has `describeCamera()` /
`collectCameras()` (a `CameraDesc`: the frame, the frustum's window, the clipping range, the
focus distance), `buildCameraGizmos()`, `cameraBounds()` and the `CameraGizmos` cache. The
view, the picking and the cache are `viewport_gizmos.h`'s, shared with the lights;
`HydraViewportWindow::primGizmos()` builds both kinds and `drawPrimGizmos()` draws them.

**Left out**: the depth of field (`fStop`), the full frustum to the far clipping plane, a
camera's name beside it, and handles to drag the focus distance or the focal length.

**Tests**: `tests/viewport_cameras_test.cpp` (usdcc_tests): a perspective, an orthographic, a
scaled and a shifted camera described, and those left out; the short frustum's lines and
size from two distances, the box, the selected one's near plane, focus and cross, the camera
looked through left out; a click, the bounds, the cache. `viewport_display_test.cpp` has the
option.

**Checked in the app** (macOS, Storm, from the viewport's own pictures): three cameras
through the orbit camera, a perspective one selected with a focus distance and an
orthographic one selected; a click on a camera's lines selects it; through a stage camera,
that camera isn't drawn; Fit to View frames a selected camera; Camera gizmos Off
draws none. Not looked at in the app: another renderer, a camera behind geometry, cameras
inside instances.
