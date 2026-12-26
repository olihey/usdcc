# Checks phase 2's effect frames of one frame_check.py run against the frames without them
# (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2). Usage: python effects_check.py <dir>
# Needs Pillow and NumPy. Exit 0 if every check passes, 1 if one fails, 2 if the run has no
# effect frames (a build before phase 2).
import json
import os
import sys

import numpy as np
from PIL import Image

folder = sys.argv[1]
frames = json.load(open(os.path.join(folder, "result.json")))["frames"]
if "effects_storm_base" not in frames:
    print("effects: no effect frames in this run")
    sys.exit(2)


def load(name):
    return np.asarray(Image.open(os.path.join(folder, name + ".png")).convert("RGB")).astype(np.int16)


def difference(base_name, name):
    """Pixels that changed by more than 12 levels in a channel, how many of them got darker or
    brighter (summed over the channels), and whether the top left corner, background only,
    stayed as it was."""
    base, other = load(base_name), load(name)
    changed = int((np.abs(other - base).max(axis=2) > 12).sum())
    shift = other.sum(axis=2) - base.sum(axis=2)
    corner = bool((base[:40, :40] == other[:40, :40]).all())
    return {"changed": changed, "darker": int((shift < -12).sum()), "brighter": int((shift > 12).sum()),
            "corner": corner, "pixels": base.shape[0] * base.shape[1]}


failed = 0


def check(ok, what, d=None):
    global failed
    failed += not ok
    detail = "" if d is None else (f" (changed {d['changed']}, darker {d['darker']}, brighter {d['brighter']}, "
                                   f"background {'kept' if d['corner'] else 'CHANGED'})")
    print(f"{'PASS' if ok else 'FAIL'}  {what}{detail}")


def darkens(d, share):
    # Ambient occlusion: at least `share` of the frame darker, hardly a pixel brighter, the
    # background untouched.
    return d["changed"] > d["pixels"] * share and d["brighter"] <= d["changed"] // 100 and d["corner"]


def smooths(d):
    # FXAA: edge pixels only, both ways, the background untouched.
    return 100 < d["changed"] < d["pixels"] // 50 and d["darker"] > 0 and d["brighter"] > 0 and d["corner"]


d = difference("effects_storm_base", "effects_storm_ao")
check(darkens(d, 0.01), "Storm, ambient occlusion: darkens where things meet", d)
d = difference("effects_storm_base", "effects_storm_fxaa")
check(smooths(d), "Storm, FXAA: smooths edges only", d)
d = difference("effects_storm_ao", "effects_storm_both")
check(smooths(d), "Storm, both: FXAA over ambient occlusion", d)
d = difference("effects_storm_wireframe", "effects_storm_wireframe_ao")
check(d["changed"] == 0 and d["darker"] == 0 and d["brighter"] == 0, "Storm, Wireframe: no ambient occlusion", d)
d = difference("effects_storm_base", "effects_storm_base_again")
check(d["changed"] == 0 and d["darker"] == 0 and d["brighter"] == 0, "Storm, both off again: the first frame", d)
if "effects_embree_base" in frames:
    d = difference("effects_embree_base", "effects_embree_ao")
    check(darkens(d, 0.005), "Embree, ambient occlusion: darkens where things meet", d)
    d = difference("effects_embree_base", "effects_embree_fxaa")
    check(smooths(d), "Embree, FXAA: smooths edges only", d)
sys.exit(1 if failed else 0)
