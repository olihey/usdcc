# Removing Outline Hulls

**Tools > Sketchfab > Remove outlines** takes the fake outlines out of a toon model, so that a
line renderer such as usdcc NPR can draw proper ones.

**Status:** built 2026-12-30. Checked with made-up shapes and with real models given an outline
the way Blender's Solidify makes one (§6). Not yet tried on a toon model from Sketchfab.

## 1. What an outline hull is

Many toon models (Sketchfab, VRoid) draw their outlines as an "inverted hull": a copy of the
model, a little bigger and turned inside out, in the line's color. A viewer that culls back faces
shows only its rim. One that doesn't, as usdcc's viewport by default and every path tracer, shows
the model covered in it ([MESH_IMPORT.md](MESH_IMPORT.md) §6). **Cull Backfaces** makes it look
right in Storm, but the faces are still there for a line renderer to draw lines around.

## 2. What the command does

It works on the whole current stage, on the edit target, as one undo step:

| The outline is | What happens |
|---|---|
| A mesh of its own | The mesh is **deactivated**. This is how a glTF with a line material comes in: the reader makes a mesh for each material |
| Part of the model's mesh | Its faces are **cut** from the mesh |
| A mesh of its own, with other prims below it | Its faces are cut, as deactivating it would take those prims too |

A toast says how much went. The Log panel names each mesh, at the Debug level, and each one that
was left alone, with why.

**Cutting** rewrites `faceVertexCounts` and `faceVertexIndices`, and with them all that is counted
by face or by corner: `uniform` and `faceVarying` primvars and normals (their time samples too, and
only the indices of indexed ones), `holeIndices`, and the subsets of faces. A subset left empty is
deactivated. **The points stay**, those of the cut faces too: skinning, blend shapes, animated
points and `vertex` primvars then fit as they are.

**A mesh is left alone** when the edit wouldn't work: the edit target is locked, or its variant
doesn't reach the mesh, or a stronger layer has an opinion that would hide it, or the mesh's faces
change over time. Meshes inside instances aren't searched. The toast says how many instances there
are.

## 3. How it finds them

By shape. Names and materials differ from model to model, and an exporter can lose
`doubleSided`, so neither counts.

1. **Parts.** Each mesh is split by material, and then into the pieces that hang together by their
   edges. Points in the same place count as one, as files split them at UV seams.
2. **Inside out.** A part whose faces look at its own middle may be an outline. One whose faces
   look away from it is the model.
3. **It wraps something.** 256 rays go from places spread evenly over the part, the way its faces
   look. At least 80 % have to meet a surface that faces the part, within 5 % of the part's
   diagonal (or 2 % of the diagonal of all that has its material on the mesh, if that is more), and
   at gaps that are alike.
4. **It isn't a lining.** A coat's lining is inside out and wraps what wears it, too. If half of the
   rays the other way meet the back of a surface closer than the first, the part belongs to that
   one.
5. **The rest of the material.** When 80 % of the area with a material is outline, so are its parts
   that steps 2 and 3 couldn't tell, such as flat ones. Parts that are plainly a model stay: eyes
   painted with the line's black.

It looks at the first time of the stage's animation. Meshes under one skeleton are compared as they
are stored, before skinning.

## 4. What it gets wrong

- **Flat outlines with a material of their own,** hair cards for example, aren't found when most of
  what has that material is flat: a sheet has no inside.
- **An outline closer to a garment over it than to the model under it** looks the same as a lining,
  and stays.
- **An outline thicker than step 3's limit** stays. So does one that is thick for the detail under
  it, where it folds into itself: the kings' ornament in §6.
- **A shell that isn't an outline** but has its shape, such as the inner wall of a glass modelled
  apart from the outer one, close around a drink, would be taken out. Undo brings it back.

## 5. In the code

| What | Where |
|---|---|
| `findOutlineHulls()`, `removeOutlineHulls()` | `outline_hulls.h` in `usdcc_usd`, Qt-free |
| `usdcc.usd.remove_outlines(stage)` | The same from Python, for any stage: a dict of what was deactivated, cut and skipped |
| The menu entry | The shipped plugin SketchFabFix (`src/plugins/sketchfab_fix`) |
| Tests | `tests/outline_hulls_test.cpp`, `tests/outline_hulls_python_test.cpp` |

All edits of a run are made in one change block, so panels refresh once.

## 6. Measured

On 2026-12-30, macOS arm64 with OpenUSD 26.11, with models from OpenUSD's and MaterialX's
resources, as they are and with an outline added: every mesh copied, moved out along its smoothed
normals by 0.2 % of the scene's size and turned round, once as a mesh of its own and once inside
the model's mesh.

| Model | Faces | Found as it is | Outline faces found | Time, with the outline |
|---|---|---|---|---|
| Boombox | 6,036 | none | all, in both | under 0.01 s |
| Teapot | 12,600 | none | all, in both | 0.01 s |
| Shader ball | 88,264 | none | all, in both | 0.06 s |
| Chess set | 1,500,224 | none | all as meshes of their own, 1,461,696 (97 %) inside the model's | 1.0 s |

Nothing of the models themselves was taken for an outline. What stayed in the chess set is the
ornament on both kings (18,304 faces each), and 384 and 576 faces on each bishop and queen. The 2 %
in step 3 was chosen with the chess set: with 1 % another 9,216 faces of the kings stayed. These
outlines are all generated, none is from a model made with one.
