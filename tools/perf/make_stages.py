"""Make the large test stages for the performance baseline (docs/PERFORMANCE_BASELINE.md).

    PYTHONPATH=<OpenUSD>/lib/python3.13/site-packages python3 tools/perf/make_stages.py <out folder>

Needs only OpenUSD's Python bindings (no numpy). Everything is deterministic: the same
OpenUSD version gives the same files. Writes four binary .usdc stages into <out folder>,
which should be outside the repository (they total about 220 MB):

deep_100k.usdc
    A deep hierarchy of 103,765 prims: /World and seven levels of Xforms under it, each
    with four child Xforms (21,844 Xforms, the 16,384 of the last level the leaves), and
    five Mesh children (an 8-point cube) under each leaf (81,920 Meshes). Every Xform has a
    translate op; every Mesh has a displayColor primvar.

heavy_mesh.usdc
    Four grid Meshes of 1,500 x 1,500 points (2.25 M points, 2.25 M quads each, 9 M points in
    all), each with normals (vertex), st (vertex, texCoord2f), displayColor (vertex) and a
    float primvar "weight" (vertex), plus extent.

anim_1000.usdc
    250 Xforms with a Cube under each. Each Xform has four animated attributes with a time
    sample on every frame 1..500: xformOp:translate, xformOp:rotateXYZ, xformOp:scale and a
    custom double "userProperties:weight" (1,000 animated attributes, 500,000 samples).
    The stage's time range is 1..500.

instancing.usdc
    Two kinds of instancing:
    - /World/Props: 10,000 Xforms, each instanceable and referencing /Prototypes/Prop, a
      class prim holding a 10-Mesh "prop" (10,000 instances, 100,000 instance-proxy Meshes);
    - /World/Scatter: a PointInstancer with 3 prototypes (a cube, a sphere, a cone) and
      500,000 instances (positions, orientations, scales, protoIndices).
"""

from __future__ import annotations

import math
import random
import sys
import time
from pathlib import Path

from pxr import Gf, Sdf, Usd, UsdGeom, Vt

CUBE_POINTS = [
    (-0.5, -0.5, 0.5), (0.5, -0.5, 0.5), (-0.5, 0.5, 0.5), (0.5, 0.5, 0.5),
    (-0.5, 0.5, -0.5), (0.5, 0.5, -0.5), (-0.5, -0.5, -0.5), (0.5, -0.5, -0.5),
]
CUBE_COUNTS = [4, 4, 4, 4, 4, 4]
CUBE_INDICES = [0, 1, 3, 2, 2, 3, 5, 4, 4, 5, 7, 6, 6, 7, 1, 0, 1, 7, 5, 3, 6, 0, 2, 4]


def _new_stage(path: Path, up_axis: str = "Y") -> Usd.Stage:
    if path.exists():
        path.unlink()
    stage = Usd.Stage.CreateNew(str(path))
    UsdGeom.SetStageUpAxis(stage, up_axis)
    UsdGeom.SetStageMetersPerUnit(stage, 0.01)
    return stage


def _spec(layer: Sdf.Layer, path: str, type_name: str) -> Sdf.PrimSpec:
    spec = Sdf.CreatePrimInLayer(layer, path)
    spec.specifier = Sdf.SpecifierDef
    spec.typeName = type_name
    return spec


def _attr(spec: Sdf.PrimSpec, name: str, type_name, value, uniform: bool = False,
          interpolation: str | None = None) -> Sdf.AttributeSpec:
    attr = Sdf.AttributeSpec(spec, name, type_name,
                             Sdf.VariabilityUniform if uniform else Sdf.VariabilityVarying)
    if value is not None:
        attr.default = value
    if interpolation:
        attr.SetInfo("interpolation", interpolation)
    return attr


def _cube_mesh_spec(layer: Sdf.Layer, path: str, color) -> None:
    spec = _spec(layer, path, "Mesh")
    _attr(spec, "points", Sdf.ValueTypeNames.Point3fArray, Vt.Vec3fArray(CUBE_POINTS))
    _attr(spec, "faceVertexCounts", Sdf.ValueTypeNames.IntArray, Vt.IntArray(CUBE_COUNTS))
    _attr(spec, "faceVertexIndices", Sdf.ValueTypeNames.IntArray, Vt.IntArray(CUBE_INDICES))
    _attr(spec, "extent", Sdf.ValueTypeNames.Float3Array,
          Vt.Vec3fArray([(-0.5, -0.5, -0.5), (0.5, 0.5, 0.5)]))
    _attr(spec, "primvars:displayColor", Sdf.ValueTypeNames.Color3fArray,
          Vt.Vec3fArray([color]), interpolation="constant")


def _translate(spec: Sdf.PrimSpec, value) -> None:
    _attr(spec, "xformOp:translate", Sdf.ValueTypeNames.Double3, Gf.Vec3d(*value))
    _attr(spec, "xformOpOrder", Sdf.ValueTypeNames.TokenArray,
          Vt.TokenArray(["xformOp:translate"]), uniform=True)


def make_deep(path: Path) -> int:
    """Seven levels of 4-way Xforms, five cube Meshes under each leaf."""
    stage = _new_stage(path)
    layer = stage.GetRootLayer()
    rng = random.Random(1)
    count = 0
    with Sdf.ChangeBlock():
        _spec(layer, "/World", "Xform")
        count += 1
        level = ["/World"]
        for depth in range(7):
            next_level = []
            for parent in level:
                for i in range(4):
                    child = f"{parent}/g{depth}_{i}"
                    spec = _spec(layer, child, "Xform")
                    _translate(spec, (i * 2.0 ** (7 - depth), 0.0, depth * 0.5))
                    next_level.append(child)
                    count += 1
            level = next_level
        for leaf in level:
            for m in range(5):
                _cube_mesh_spec(layer, f"{leaf}/mesh{m}",
                                (rng.random(), rng.random(), rng.random()))
                count += 1
    stage.SetDefaultPrim(stage.GetPrimAtPath("/World"))
    layer.Save()
    return count


def _grid(n: int, size: float, offset: float):
    step = size / (n - 1)
    points = Vt.Vec3fArray([(offset + i * step, math.sin(i * 0.01) * math.cos(j * 0.01) * 5.0, j * step)
                            for j in range(n) for i in range(n)])
    counts = Vt.IntArray((n - 1) * (n - 1), 4)
    indices = []
    for j in range(n - 1):
        row = j * n
        for i in range(n - 1):
            a = row + i
            indices.extend((a, a + n, a + n + 1, a + 1))
    uv = [(i / (n - 1), j / (n - 1)) for j in range(n) for i in range(n)]
    # Built from plain tuples: iterating a Vt array of Gf vectors in Python is very slow.
    st = Vt.Vec2fArray(uv)
    colors = Vt.Vec3fArray([(u, v, 0.5) for u, v in uv])
    weight = Vt.FloatArray([u * v for u, v in uv])
    return points, counts, Vt.IntArray(indices), st, colors, weight


def make_heavy_mesh(path: Path, n: int = 1500, meshes: int = 4) -> int:
    stage = _new_stage(path)
    layer = stage.GetRootLayer()
    _spec(layer, "/World", "Xform")
    for m in range(meshes):
        points, counts, indices, st, colors, weight = _grid(n, 100.0, m * 110.0)
        normals = Vt.Vec3fArray([(0.0, 1.0, 0.0)] * len(points))
        spec = _spec(layer, f"/World/grid{m}", "Mesh")
        _attr(spec, "points", Sdf.ValueTypeNames.Point3fArray, points)
        _attr(spec, "faceVertexCounts", Sdf.ValueTypeNames.IntArray, counts)
        _attr(spec, "faceVertexIndices", Sdf.ValueTypeNames.IntArray, indices)
        _attr(spec, "extent", Sdf.ValueTypeNames.Float3Array,
              Vt.Vec3fArray([(m * 110.0, -5, 0), (m * 110.0 + 100.0, 5, 100.0)]))
        _attr(spec, "normals", Sdf.ValueTypeNames.Normal3fArray, normals, interpolation="vertex")
        _attr(spec, "primvars:st", Sdf.ValueTypeNames.TexCoord2fArray, st, interpolation="vertex")
        _attr(spec, "primvars:displayColor", Sdf.ValueTypeNames.Color3fArray, colors,
              interpolation="vertex")
        _attr(spec, "primvars:weight", Sdf.ValueTypeNames.FloatArray, weight, interpolation="vertex")
    stage.SetDefaultPrim(stage.GetPrimAtPath("/World"))
    layer.Save()
    return meshes


def make_anim(path: Path, xforms: int = 250, frames: int = 500) -> int:
    stage = _new_stage(path)
    stage.SetStartTimeCode(1)
    stage.SetEndTimeCode(frames)
    stage.SetTimeCodesPerSecond(24)
    stage.SetFramesPerSecond(24)
    layer = stage.GetRootLayer()
    with Sdf.ChangeBlock():
        _spec(layer, "/World", "Xform")
        for x in range(xforms):
            p = f"/World/anim{x:03d}"
            spec = _spec(layer, p, "Xform")
            tr = _attr(spec, "xformOp:translate", Sdf.ValueTypeNames.Double3, None)
            ro = _attr(spec, "xformOp:rotateXYZ", Sdf.ValueTypeNames.Float3, None)
            sc = _attr(spec, "xformOp:scale", Sdf.ValueTypeNames.Float3, None)
            wt = _attr(spec, "userProperties:weight", Sdf.ValueTypeNames.Double, None)
            wt.custom = True
            _attr(spec, "xformOpOrder", Sdf.ValueTypeNames.TokenArray,
                  Vt.TokenArray(["xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale"]),
                  uniform=True)
            gx, gz = (x % 25) * 3.0, (x // 25) * 3.0
            for f in range(1, frames + 1):
                t = f / 24.0 + x * 0.1
                layer.SetTimeSample(tr.path, f, Gf.Vec3d(gx, math.sin(t) * 2.0, gz))
                layer.SetTimeSample(ro.path, f, Gf.Vec3f(0, (f * 3 + x) % 360, 0))
                s = 0.75 + 0.25 * math.cos(t)
                layer.SetTimeSample(sc.path, f, Gf.Vec3f(s, s, s))
                layer.SetTimeSample(wt.path, f, math.sin(t * 0.5))
            cube = _spec(layer, f"{p}/cube", "Cube")
            _attr(cube, "size", Sdf.ValueTypeNames.Double, 1.0)
    stage.SetDefaultPrim(stage.GetPrimAtPath("/World"))
    layer.Save()
    return xforms * 4


def make_instancing(path: Path, props: int = 10_000, prop_meshes: int = 10,
                    points: int = 500_000) -> int:
    stage = _new_stage(path)
    layer = stage.GetRootLayer()
    rng = random.Random(4)
    with Sdf.ChangeBlock():
        proto = Sdf.CreatePrimInLayer(layer, "/Prototypes/Prop")
        proto.specifier = Sdf.SpecifierClass
        proto.typeName = "Xform"
        layer.GetPrimAtPath("/Prototypes").specifier = Sdf.SpecifierClass
        for m in range(prop_meshes):
            mesh = f"/Prototypes/Prop/part{m}"
            _cube_mesh_spec(layer, mesh, (m / prop_meshes, 0.4, 0.6))
            _translate(layer.GetPrimAtPath(mesh), (0.0, m * 1.1, 0.0))
        _spec(layer, "/World", "Xform")
        _spec(layer, "/World/Props", "Xform")
        side = math.ceil(math.sqrt(props))
        for i in range(props):
            spec = _spec(layer, f"/World/Props/prop{i:05d}", "Xform")
            spec.referenceList.Prepend(Sdf.Reference(primPath="/Prototypes/Prop"))
            spec.instanceable = True
            _translate(spec, ((i % side) * 3.0, 0.0, (i // side) * 3.0))
    scatter = UsdGeom.PointInstancer.Define(stage, "/World/Scatter")
    protos = [
        UsdGeom.Cube.Define(stage, "/World/Scatter/Protos/cube").GetPrim(),
        UsdGeom.Sphere.Define(stage, "/World/Scatter/Protos/sphere").GetPrim(),
        UsdGeom.Cone.Define(stage, "/World/Scatter/Protos/cone").GetPrim(),
    ]
    scatter.CreatePrototypesRel().SetTargets([p.GetPath() for p in protos])
    scatter.CreatePositionsAttr(Vt.Vec3fArray(
        [(rng.uniform(-500, 500), rng.uniform(0, 20), rng.uniform(-500, 500)) for _ in range(points)]))
    scatter.CreateOrientationsAttr(Vt.QuathArray(points, Gf.Quath(1, 0, 0, 0)))
    scatter.CreateScalesAttr(Vt.Vec3fArray([(s, s, s) for s in (rng.uniform(0.2, 1.0) for _ in range(points))]))
    scatter.CreateProtoIndicesAttr(Vt.IntArray([rng.randrange(3) for _ in range(points)]))
    stage.SetDefaultPrim(stage.GetPrimAtPath("/World"))
    layer.Save()
    return props + points


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__)
        return 2
    out = Path(argv[1]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    for name, make in (("deep_100k.usdc", make_deep), ("heavy_mesh.usdc", make_heavy_mesh),
                       ("anim_1000.usdc", make_anim), ("instancing.usdc", make_instancing)):
        start = time.perf_counter()
        n = make(out / name)
        size = (out / name).stat().st_size / 1e6
        print(f"{name}: {n:,} ({size:.0f} MB) in {time.perf_counter() - start:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
