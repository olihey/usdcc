# HVT frame check

Compares the viewport's frames drawn by `UsdImagingGLEngine` with those drawn through the
Hydra Viewport Toolbox (`USDCC_VIEWPORT_HVT=1`), for each shading mode and display option.
It is the image check of route B's phase 1, step 3 ([HYDRA_VIEWPORT_TOOLBOX.md](../../docs/HYDRA_VIEWPORT_TOOLBOX.md)
§6 "Step 3: drawing").

- `frames_stage.usda`: the stage. It has a Catmull-Clark cube, for complexity; a cube with
  a material, for Scene Materials; two single-sided planes, one facing away, for Cull
  Backfaces; guide, proxy and render prims; and a distant light, for Scene Lights.
- `frame_check.py`: runs inside usdcc (`--script`). It fixes the window's size, opens the
  stage and saves a frame after each option. It sets each option through the viewport's own
  options menu, by the entry's objectName. It does Storm first, then a few options with
  Embree.
- `compare_frames.py`: compares two runs frame by frame. It needs Pillow and NumPy.
- `run.py`: runs the check with the engine, then with HVT, then compares them.

## Running it

Build `usdcc` first, and set up its environment as for any run of the program: OpenUSD's
libraries and plugins on the path, Qt's files beside the program. Then:

```
python tools/hvt_frames/run.py --exe <path to usdcc>
```

It uses the test profile `hvtframes` (`--profile`), never the real one. The frames go into
the system's temporary folder (`--out`), in `engine/`, `hvt/` and `diff/`. `diff/` holds
the engine's frame, HVT's and their difference side by side, for each frame that differs.

On 2026-12-04 on Windows, on Linux (WSL) and on macOS, every Storm frame was identical. The Embree frames differed only
along grid lines where the ground plane cuts through geometry: there a line's depth nearly
equals Embree's, and its dotted pieces land on different pixels in each run. This is not
[#223](https://github.com/olihey/usdcc/issues/223), which hides the grid over Embree's
background on both paths alike (on Windows and Linux; on macOS the Metal composite hides
it).

## Limits

- The check script needs PySide6 in usdcc's Python, for the timer and the menu: a build
  with `external/pyside-install` (`tools/build_pyside.py`, or the CI's asset). On Linux
  that means building PySide first; shiboken also needs `external/libclang`.
- In WSL, set `QT_QPA_PLATFORM=xcb` (WSLg's X11), and the GPU variables of
  [LINUX_WSL.md](../../docs/LINUX_WSL.md). WSL's Python has no Pillow, so use `--no-compare`
  there and run `compare_frames.py` on Windows over `/mnt/c`.
- The viewport draws on screen. Don't use the machine while it runs: a window in front of
  the viewport can change its frames.
- A frame is compared only within one machine. Two GPUs or drivers draw differently.
