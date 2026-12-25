# HVT frame check

Compares the viewport's frames drawn by `UsdImagingGLEngine` with those drawn through the
Hydra Viewport Toolbox (HVT), for each shading mode, display option and view transform, and
what a grid of clicks picks. It is the image check of route B's phase 1, steps 3 to 6
([HYDRA_VIEWPORT_TOOLBOX.md](../../docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6).

**Since step 7 the viewport has only HVT.** Two runs of today's build draw the same way, so
they only show that a frame is repeatable. To compare with the engine, run the engine path
(`--only engine`) with a build of the last commit that had both, "steps 4 to 6" of #187
(the variable `USDCC_VIEWPORT_HVT` chose the path then), into the same `--out`; then run
today's build with `--only hvt`, which compares the two folders. Or compare two HVT builds,
before and after a change, the same way.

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
  At the end, where the build has phase 2's effects, it opens `effects_stage.usda` (things
  standing on a ground and against a wall) and saves frames without and with ambient
  occlusion and FXAA, on Storm and Embree.
- `compare_frames.py`: compares two runs frame by frame, then their picks and Embree's
  settings. It needs Pillow and NumPy.
- `effects_check.py`: checks one run's effect frames against the frames without: ambient
  occlusion darkens and brightens nothing, FXAA changes edge pixels only, neither touches the
  background, AO is off in Wireframe. `run.py` calls it on the HVT run.
- Phase 3's outline, where the build has `Viewport/hvtOutline`: before the effects,
  `frame_check.py` selects six things (an instance, the point instancer, prims, `/World`) and
  saves each in Solid, with SelectionOverlay's outline and with HVT's, and InstA again with
  InstB switched off. `outline_check.py` checks that HVT outlines the selected prims and no
  other, everything the overlay outlines, and InstA whole behind InstB.
- `run.py`: runs the check on both paths, or one (`--only`), then compares them, and runs
  `effects_check.py` and `outline_check.py` on the HVT run. `--only-outline` runs only the
  outline part, in a folder `outline`, and checks it.

## Running it

Build `usdcc` first, and set up its environment as for any run of the program: OpenUSD's
libraries and plugins on the path, Qt's files beside the program. Then:

```
python tools/hvt_frames/run.py --exe <path to usdcc>
```

It uses the test profile `hvtframes` (`--profile`), never the real one. The frames go into
the system's temporary folder (`--out`), in `engine/`, `hvt/` and `diff/`. `diff/` holds
the engine's frame, HVT's and their difference side by side, for each frame that differs.
`--no-ocio` runs without an OCIO config, so colour is Hydra's sRGB; its folders end in
`_srgb`.

On 2026-12-04 on Windows, on Linux (WSL) and on macOS, every Storm frame was identical,
with steps 4 to 6's check before and after the engine went, and so were the clicks and
Embree's settings. Phase 2's effect checks passed on Windows and macOS. The Embree frames differed only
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
- The viewport draws on screen. Don't use the machine while it runs, and don't run other UI
  tests beside it: a window in front of the viewport can change its frames, and one that
  takes the focus closes the options menu before its entry is triggered ("NOT FOUND").
- On macOS, the system's Python has no Pillow or NumPy: run `run.py` from a Python that
  has them (a venv is enough). A run without OCIO can take longer than the default 420 s if
  Embree is slow to converge (see HYDRA_VIEWPORT_TOOLBOX.md, "Steps 4 to 6"); give it
  `--timeout 1500`.
- A frame is compared only within one machine. Two GPUs or drivers draw differently.
