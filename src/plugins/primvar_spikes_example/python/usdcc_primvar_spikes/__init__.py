"""An example plugin (docs/done/PRIMVAR_VISUALIZERS.md section 9): a primvar visualizer, in Python.

It draws a number on each point of a mesh, such as a mask, a weight or a displacement, as a
spike out of the surface: a line along the point's normal, as long as its value. The longest
spike is as long as the viewport's Visualize > Length...; with Scale by Value, each is its
value times that length. Positive values are drawn in orange and negative ones in blue.

Select a mesh with a float vertex primvar and pick "<primvar>: Values as Spikes" in a viewport's
Visualize menu, or Show in Viewports on the primvar's row in the Primvars panel.

What it shows how to do:

- register a visualizer with ``usdcc.primvars.register_visualizer()``, saying as data which
  prims and primvars it can draw, so the menus only offer it there;
- read what it needs from the ``VisualizerInput`` it's given: the values, the points, the
  topology from the prim itself;
- keep to the line budget (``stride()``), and return lines in world space (``lines()``) with a
  colour for each (``Lines``);
- use numpy when it's there, and plain Python when it isn't.
"""

from __future__ import annotations

from typing import Any

from pxr import UsdGeom

import usdcc.primvars

try:
    import numpy
except ImportError:  # the normals are worked out in Python, more slowly
    numpy = None

VISUALIZER_SUFFIX = ".spikes"  # after the plugin's id, as the visualizer's
POSITIVE = (1.0, 0.6, 0.2, 1.0)
NEGATIVE = (0.3, 0.6, 1.0, 1.0)


def point_normals(points: Any, counts: Any, indices: Any) -> list[tuple[float, float, float]]:
    """Each point's normal: the sum of its faces' own normals, each as long as twice the face's
    area (a fan of cross products from the face's first corner)."""
    if numpy is not None:
        p = numpy.asarray(points, dtype=float)
        counts = numpy.asarray(counts, dtype=int)
        indices = numpy.asarray(indices, dtype=int)
        normals = numpy.zeros_like(p)
        starts = numpy.concatenate(([0], numpy.cumsum(counts)[:-1]))
        for start, count in zip(starts, counts):
            face = indices[start:start + count]
            if count < 3:
                continue
            first = p[face[0]]
            normal = numpy.cross(p[face[1:-1]] - first, p[face[2:]] - first).sum(axis=0)
            numpy.add.at(normals, face, normal)
        return [tuple(n) for n in normals]
    normals = [[0.0, 0.0, 0.0] for _ in points]
    start = 0
    for count in counts:
        face = list(indices[start:start + count])
        start += count
        if count < 3:
            continue
        first = points[face[0]]
        normal = [0.0, 0.0, 0.0]
        for a, b in zip(face[1:-1], face[2:]):
            u = [points[a][i] - first[i] for i in range(3)]
            v = [points[b][i] - first[i] for i in range(3)]
            cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            normal = [normal[i] + cross[i] for i in range(3)]
        for index in face:
            normals[index] = [normals[index][i] + normal[i] for i in range(3)]
    return [tuple(n) for n in normals]


def build(given: usdcc.primvars.VisualizerInput) -> usdcc.primvars.Lines | str:
    """The spikes of one mesh. Runs on the main thread, each time the lines are rebuilt."""
    values = given.values()
    points = given.points()
    if values is None or not points:
        return "The mesh has no points."
    if len(values) != len(points):
        return f"{len(values)} values for {len(points)} points."
    mesh = UsdGeom.Mesh(given.prim)
    normals = point_normals(points, mesh.GetFaceVertexCountsAttr().Get(given.time) or [],
                            mesh.GetFaceVertexIndicesAttr().Get(given.time) or [])
    largest = max((abs(float(v)) for v in values), default=0.0)
    if largest == 0.0:
        return "Every value is 0."

    stride = given.stride(len(points))
    anchors, directions, colors = [], [], []
    for point in range(0, len(points), stride):
        value = float(values[point])
        normal = normals[point]
        size = sum(c * c for c in normal) ** 0.5
        if value == 0.0 or size == 0.0:
            continue
        # As long as `length` for the largest value, or the value times `length` with Scale by
        # Value: lines(scaled=True) multiplies each direction's own length by `length`.
        scale = value / size if given.scale_by_value else value / largest / size
        anchors.append(points[point])
        directions.append(tuple(c * scale for c in normal))
        colors.append(POSITIVE if value > 0.0 else NEGATIVE)
    lines = given.lines(anchors, directions, normals=True, scaled=True)
    return usdcc.primvars.Lines(lines, colors, elements=len(points), stride=stride)


def activate(plugin: Any) -> None:
    usdcc.primvars.register_visualizer(plugin.id + VISUALIZER_SUFFIX, "Values as Spikes", build, prim_types=["Mesh"],
                                       types=["float", "double", "half"], interpolations=["vertex", "varying"],
                                       sources=["primvar"], color=POSITIVE)
