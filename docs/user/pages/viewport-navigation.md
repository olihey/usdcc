# Moving around the viewport

![The viewport](images/viewport.png){ width="640" }

## With a mouse

Out of the box, usdcc uses these buttons:

| To | Do this |
|---|---|
| **Orbit** around the scene | ++alt++ + drag with the left button |
| **Pan** sideways | Drag with the middle button |
| **Zoom** | Turn the wheel, or ++alt++ + drag with the right button |

A zoom drag moves closer when you drag right or up, and away when you drag left or down.

## With a trackpad

| To | Do this |
|---|---|
| **Zoom** | Pinch |
| **Orbit** | Scroll with two fingers |
| **Pan** | ++shift++ + scroll with two fingers |
| **Zoom** | ++ctrl++ + scroll with two fingers |

Two-finger scrolling orbits and pans on macOS only. On Windows and Linux it zooms, as a
mouse wheel does, until you set **Two-finger scroll** to **Pan and orbit** in
[the settings](#settings). On Windows a trackpad always behaves as a wheel.

## Fit the view

| Key | Does |
|---|---|
| ++f++ | Fits the selected prims in the viewport, or the whole stage when nothing is selected |
| ++shift+f++ | The same in every viewport on screen |

This is the quickest way back when you've lost the scene.

![Four viewports on the same stage](images/workspace-four-view.png)

## Use another application's buttons

If your hands know Maya, Blender or 3ds Max, choose its scheme in
**Edit > Settings... > Navigation > Scheme**:

| Scheme | Orbit | Pan | Zoom |
|---|---|---|---|
| **usdcc** (the default) | ++alt++ + Left | Middle | ++alt++ + Right |
| **Maya** | ++alt++ + Left | ++alt++ + Middle | ++alt++ + Right |
| **Blender** | Middle | ++shift++ + Middle | ++ctrl++ + Middle |
| **3ds Max** | ++alt++ + Middle | Middle | ++ctrl+alt++ + Middle |

The wheel zooms in every scheme.

![Settings > Navigation](images/settings-navigation.png){ width="620" }

The picture is from macOS, which draws ++alt++ as ⌥.

To make a scheme of your own, start from the nearest one and change a binding: click its
field in the settings, then press the mouse button on it with the keys held. ++esc++ leaves
it as it was. Two things can't be bound, because other things need them: the left button
without ++alt++, which selects and drives the tools, and the right button alone, which opens
menus.

## Settings

**Edit > Settings... > Navigation** also has:

| Setting | Does |
|---|---|
| **Zoom speed** | How far a wheel step and a zoom drag go |
| **Invert zoom** | The wheel and a zoom drag go the other way |
| **Zoom to cursor in 3D views** | The wheel moves towards what the cursor is on, not towards the middle of the view |
| **Two-finger scroll** | **Zoom**, as a wheel, or **Pan and orbit** |

## The other views

The same scheme works in the 2D editors: the Curve Editor, the Dope Sheet, the UV view and
the Material Editor. They pan and zoom with the scheme's buttons, and ++f++ fits the
content of the one you last clicked in. They have no orbit.
