# Viewport frame check

Compares the viewport's frames before and after a change: for each shading mode, display
option and view transform, and what a grid of clicks picks. Run it when a change touches how
the viewport draws ([VIEWPORT_HYDRA.md](../../docs/done/VIEWPORT_HYDRA.md)).

- `frames_stage.usda`: the stage. It has a Catmull-Clark cube with a float primvar, for
  complexity and Color By; a cube with a material, for Scene Materials; two single-sided
  planes, one facing away, for Cull Backfaces; guide, proxy and render prims; two native
  instances and a point instancer, for the highlight and picking; and a distant light, for
  Scene Lights.
- `frame_check.py`: runs inside usdcc (`--script`). It fixes the window's size, opens
  another stage and then this one (a change of stage), and saves a frame after each option.
  It sets each option through the viewport's own options menu, by the entry's objectName.
  It does Storm first (shading, complexity, display options, render scale, selection, each
  view transform, instances selected, a 16 × 10 grid of clicks, Color By), then a few with
  Embree, whose renderer settings it saves too.
- `compare_frames.py`: compares two runs frame by frame, then their picks and Embree's
  settings. It needs Pillow and NumPy.
- `run.py`: runs the check in one build, then compares it with an earlier run (`--against`).

## Running it

Set up the environment as for any run of the program: OpenUSD's libraries and plugins on the
path, Qt's files beside the program. Then, with a build from before the change and one after:

```
python tools/viewport_frames/run.py --exe <path to the old usdcc> --name before
python tools/viewport_frames/run.py --exe <path to the new usdcc> --name after --against before
```

It uses the test profile `viewportframes` (`--profile`), never the real one. The frames go
into the system's temporary folder (`--out`). `before_after_diff/` holds the old frame, the
new one and their difference side by side, for each frame that differs. `--no-ocio` runs
without an OCIO config, so colour is Hydra's sRGB.

Storm's frames are repeatable: they should be identical, and so should the clicks. Embree's
differ a little from run to run, along grid lines where the ground plane cuts through
geometry: there a line's depth nearly equals Embree's. Take `before` twice to see how much.

## Limits

- The check script needs PySide6 in usdcc's Python, for the timer and the menu: a build
  with `external/pyside-install` (`tools/build_pyside.py`, or the CI's asset). On Linux
  that means building PySide first; shiboken also needs `external/libclang`.
- In WSL, set `QT_QPA_PLATFORM=xcb` (WSLg's X11), and the GPU variables of
  [LINUX_WSL.md](../../docs/LINUX_WSL.md). WSL's Python has no Pillow, so leave out
  `--against` there and run `compare_frames.py` on Windows over `/mnt/c`.
- The viewport draws on screen. Don't use the machine while it runs, and don't run other UI
  tests beside it: a window in front of the viewport can change its frames, and one that
  takes the focus closes the options menu before its entry is triggered ("NOT FOUND").
- On macOS, the system's Python has no Pillow or NumPy: run `run.py` from a Python that
  has them (a venv is enough). A run without OCIO can take longer than the default 420 s if
  Embree is slow to converge; give it `--timeout 1500`.
- A frame is compared only within one machine. Two GPUs or drivers draw differently.
