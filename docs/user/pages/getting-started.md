# Getting started

This page takes you from installing usdcc to a saved change in a scene. It takes about ten
minutes.

## 1. Install usdcc

Download the latest release from the
[releases page](https://github.com/olihey/usdcc/releases) and pick the file for your system:

| System | File | How to install |
|---|---|---|
| Windows | `usdcc-win-Setup.exe` | Run it |
| Windows, without an installer | `usdcc-<version>-windows-x64.7z` | Unpack it anywhere and run `usdcc.exe` |
| Linux | `usdcc-<version>-linux-x64.tar.xz` | Unpack it anywhere and run `./usdcc` in its folder |
| macOS (Apple Silicon) | `usdcc-<version>-macos-arm64.dmg` | Open it and drag usdcc to Applications |

Not every release has a file for every system.

!!! note "macOS refuses to open usdcc the first time"
    The app isn't signed with an Apple Developer ID yet. Open it once, then go to
    **System Settings > Privacy & Security** and click **Open Anyway**.

## 2. Start usdcc

The window opens with three panels and no scene: the **Outliner** on the left, a
**Viewport** in the middle and the **Attributes** on the right.

![The usdcc window before a stage is open](images/first-start.png)

## 3. Open a scene

USD calls an opened scene a **stage**.

1. Download the sample scene, [table.usda](sample/table.usda).
2. Choose **File > Open Stage...** (++ctrl+o++) and pick the file.

The viewport shows the scene, and the Outliner lists its **prims**: the objects, lights and
cameras the stage is made of, as a tree.

![The sample scene open in usdcc](images/window-overview.png)

## 4. Look around

With the mouse over the viewport:

| To | Do this |
|---|---|
| Orbit | Hold ++alt++ and drag with the left button |
| Pan | Drag with the middle button |
| Zoom | Turn the wheel |
| Fit the scene, or what's selected, in the view | Press ++f++ |

[Moving around the viewport](viewport-navigation.md) has the rest, including trackpads and
the mouse buttons Maya, Blender and 3ds Max use.

## 5. Select a prim

Click the ball in the viewport, or click **Ball** in the Outliner. Both select the same
prim:

- The viewport draws an orange outline around it.
- The Outliner highlights its row.
- The Attributes panel shows its values.

In the viewport, ++shift++ and a click adds a prim to the selection, and ++ctrl++ and a
click takes one out. A click on empty space selects nothing.

## 6. Move it

1. Press ++w++ for the **Move** tool, or click it in the tool rail at the left edge of the
   window. Handles appear on the ball.
2. Drag an arrow to move the ball along that axis. Drag one of the small squares to move
   it in a plane.

![The Move tool's handles on the ball](images/move-tool.png)

The **Translate** values in the Attributes panel follow as you drag. ++ctrl+z++ undoes the
move, and ++ctrl+shift+z++ redoes it.

The other tools work the same way:

| Key | Tool |
|---|---|
| ++q++ | Select |
| ++w++ | Move |
| ++e++ | Rotate |
| ++r++ | Scale |

## 7. Change a value

With the ball selected, find **Sphere > Radius** in the Attributes panel, type `0.2` and
press ++enter++. The ball grows in the viewport.

![The Attributes panel with the ball selected](images/attributes.png){ width="360" }

Every change you make this way is one undo step.

## 8. Save

Choose **File > Save Stage** (++ctrl+s++). To keep the sample file as it was, use
**File > Save Stage As...** and give the scene a new name.

The right end of the status bar says which file your edits go to: **Editing: table.usda**.

## Where to go next

- [The interface](interface.md) explains every part of the window.
- [Moving around the viewport](viewport-navigation.md) covers navigation in full.
