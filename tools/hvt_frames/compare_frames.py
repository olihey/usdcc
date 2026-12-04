# Compares the frames of two frame_check.py runs (engine, HVT) by name, pixel by pixel.
# Usage: python compare_frames.py <dirA> <dirB> [<diffDir>]
# Needs Pillow and NumPy. With <diffDir>, saves A | B | the difference (x8) for each frame
# that differs.
import json
import os
import sys

import numpy as np
from PIL import Image

a_dir, b_dir = sys.argv[1], sys.argv[2]
diff_dir = sys.argv[3] if len(sys.argv) > 3 else None
if diff_dir:
    os.makedirs(diff_dir, exist_ok=True)
names = json.load(open(os.path.join(a_dir, "result.json")))["frames"]
for name in names:
    pa, pb = os.path.join(a_dir, name + ".png"), os.path.join(b_dir, name + ".png")
    if not os.path.exists(pb):
        print(f"{name:34s} missing in B")
        continue
    a = np.asarray(Image.open(pa).convert("RGB")).astype(np.int16)
    b = np.asarray(Image.open(pb).convert("RGB")).astype(np.int16)
    if a.shape != b.shape:
        print(f"{name:34s} size {a.shape} vs {b.shape}")
        continue
    d = np.abs(a - b).max(axis=2)
    differing = int((d > 0).sum())
    big = int((d > 8).sum())
    print(f"{name:34s} {'IDENTICAL' if differing == 0 else ''}{'' if differing == 0 else f'differ {differing:7d} px, >8: {big:7d}, max {int(d.max()):3d}'}")
    if diff_dir and differing:
        side = np.concatenate([a, b, np.repeat(np.minimum(d * 8, 255)[..., None], 3, axis=2)], axis=1)
        Image.fromarray(side.astype(np.uint8)).save(os.path.join(diff_dir, name + ".png"))
