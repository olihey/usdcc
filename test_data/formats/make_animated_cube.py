"""Writes test_data/formats/animated_cube.abc, a cube that moves over 10 frames, for the
import tests (docs/in-progress/MESH_IMPORT.md §8): Alembic is read through OpenUSD's usdAbc, which is
also what writes it here. Run with OpenUSD's Python (pxr) and plugins:

    python3 test_data/formats/make_animated_cube.py
"""

import os

from pxr import Gf, Usd, UsdGeom

HERE = os.path.dirname(os.path.abspath(__file__))

stage = Usd.Stage.CreateInMemory()
stage.SetStartTimeCode(1)
stage.SetEndTimeCode(10)
UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
root = UsdGeom.Xform.Define(stage, "/AnimatedCube")
stage.SetDefaultPrim(root.GetPrim())
mesh = UsdGeom.Mesh.Define(stage, "/AnimatedCube/CubeMesh")
points = [(x, y, z) for x in (-0.5, 0.5) for y in (-0.5, 0.5) for z in (-0.5, 0.5)]
mesh.CreatePointsAttr(points)
mesh.CreateFaceVertexCountsAttr([4] * 6)
mesh.CreateFaceVertexIndicesAttr([4, 6, 7, 5, 0, 1, 3, 2, 2, 3, 7, 6, 0, 4, 5, 1, 1, 5, 7, 3, 0, 2, 6, 4])
mesh.CreateExtentAttr([(-0.5, -0.5, -0.5), (0.5, 0.5, 0.5)])
# A matrix: Alembic's writer takes only xformOp:transform.
transform = root.AddTransformOp()
for frame in range(1, 11):
    transform.Set(Gf.Matrix4d().SetTranslate(Gf.Vec3d(0.0, 0.1 * (frame - 1), 0.0)), frame)
stage.GetRootLayer().Export(os.path.join(HERE, "animated_cube.abc"))
