# Checks phase 3's outline frames of one frame_check.py run
# (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 3): for each selection, HVT's outline
# (Viewport/hvtOutline) against SelectionOverlay's. Usage: python outline_check.py <dir>
# Needs Pillow and NumPy. Exit 0 if every check passes, 1 if one fails, 2 if the run has no
# outline frames (a build before phase 3).
#
# The two aren't drawn alike (HVT outlines each prim and instance on its own, on both sides of
# its edge, at full strength where hidden, and under the grid), so the checks are where they
# draw, not how. What HVT adds to the frame with nothing selected must lie on or near the
# selected prims, as the Solid style tints them; and the overlay's line must lie near HVT's.
# An outline around a prim that isn't selected (another instance of the same prototype) or a
# missing one fails.
import json
import os
import sys

import numpy as np
from PIL import Image

folder = sys.argv[1]
frames = json.load(open(os.path.join(folder, "result.json")))["frames"]
if "outline_hvt_none" not in frames:
    print("outline: no outline frames in this run")
    sys.exit(2)

NEAR = 8  # pixels: how far apart the two outlines' pixels may be (widths, sides, blur)


def load(name):
    return np.asarray(Image.open(os.path.join(folder, name + ".png")).convert("RGB")).astype(np.int16)


def added(name, base):
    """The pixels `name` changed from `base` by more than 24 levels in a channel."""
    return np.abs(load(name) - base).max(axis=2) > 24


def grow(mask, radius):
    """`mask` widened by `radius` pixels (a square), without SciPy."""
    out = mask.copy()
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            out |= np.roll(np.roll(mask, dy, axis=0), dx, axis=1)
    return out


failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print(f"{'PASS' if ok else 'FAIL'}  {what}")


solid_none, overlay_none, hvt_none = load("outline_solid_none"), load("outline_overlay_none"), load("outline_hvt_none")
check((overlay_none == hvt_none).all() and (solid_none == hvt_none).all(), "nothing selected: the setting changes nothing")
names = [f[len("outline_hvt_"):] for f in frames
         if f.startswith("outline_hvt_") and f != "outline_hvt_none" and not f.endswith("_alone")]
for name in names:
    hvt = added("outline_hvt_" + name, hvt_none)
    overlay = added("outline_overlay_" + name, overlay_none)
    solid = added("outline_solid_" + name, solid_none)
    h, o, s = int(hvt.sum()), int(overlay.sum()), int(solid.sum())
    if h == 0 or o == 0 or s == 0:
        check(False, f"{name}: each draws the selection (HVT {h} px, overlay {o} px, Solid {s} px)")
        continue
    # A selection with a frame of its own alone (InstA, InstB switched off): the whole of it, the
    # part another prim hides included, is in that frame's Solid tint.
    alone = None
    if f"outline_hvt_{name}_alone" in frames:
        alone = added(f"outline_solid_{name}_alone", load("outline_solid_none_alone"))
    # HVT's pixels away from every selected prim's (a prim outlined that isn't selected). A hidden
    # part has no Solid tint: the overlay's faint line marks it, or the frame alone.
    region = solid | overlay | (alone if alone is not None else False)
    stray = int((hvt & ~grow(region, NEAR)).sum())
    check(stray <= h // 50, f"{name}: no prim outlined that isn't selected (HVT {h} px, {stray} away from the selection)")
    if alone is None:
        # The overlay's line away from every one of HVT's: a selected prim HVT doesn't outline.
        missed = int((overlay & ~grow(hvt, NEAR)).sum())
        check(missed <= o // 10, f"{name}: every selected prim outlined (overlay {o} px, {missed} away from HVT's)")
    else:
        # Whole: the outline it has alone is there with the other prim in front of it too, where
        # the overlay's is cut (VIEWPORT_SELECTION.md §7).
        whole = added(f"outline_hvt_{name}_alone", load("outline_hvt_none_alone"))
        w = int(whole.sum())
        lost = int((whole & ~grow(hvt, 2)).sum())
        check(w > 0 and lost <= w // 20, f"{name}: outlined whole, behind another instance too "
                                         f"(alone {w} px, {lost} of them not drawn with it in front)")
sys.exit(1 if failed else 0)
