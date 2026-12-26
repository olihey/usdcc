"""Writes test_data/formats/draco_cube.glb, a cube whose mesh is Draco-compressed
(KHR_draco_mesh_compression), for the import tests (docs/in-progress/MESH_IMPORT.md §8). The mesh is
encoded by draco_encoder, which OpenUSD's install has when it's built with --draco; the
glTF around it is written here, with the standard library only.

    python3 test_data/formats/make_draco_cube.py <OpenUSD install>/bin/draco_encoder
"""

import json
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def cube_obj():
    """A unit cube as OBJ: 8 positions, 4 texture coordinates, 6 normals, 12 triangles."""
    lines = ["# unit cube"]
    for x in (-0.5, 0.5):
        for y in (-0.5, 0.5):
            for z in (-0.5, 0.5):
                lines.append(f"v {x} {y} {z}")
    lines += ["vt 0 0", "vt 1 0", "vt 1 1", "vt 0 1"]
    normals = [(1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1)]
    lines += [f"vn {x} {y} {z}" for x, y, z in normals]
    # Each face's four corners (1-based OBJ indices into the positions above), counter-clockwise.
    faces = [(5, 7, 8, 6), (1, 2, 4, 3), (3, 4, 8, 7), (1, 5, 6, 2), (2, 6, 8, 4), (1, 3, 7, 5)]
    for n, (a, b, c, d) in enumerate(faces, start=1):
        lines.append(f"f {a}/1/{n} {b}/2/{n} {c}/3/{n}")
        lines.append(f"f {a}/1/{n} {c}/3/{n} {d}/4/{n}")
    return "\n".join(lines) + "\n"


def main():
    encoder = sys.argv[1]
    with tempfile.TemporaryDirectory() as temp:
        obj = os.path.join(temp, "cube.obj")
        drc = os.path.join(temp, "cube.drc")
        with open(obj, "w") as out:
            out.write(cube_obj())
        # -cl 7: the default compression level; no quantisation loss worth testing for.
        subprocess.run([encoder, "-i", obj, "-o", drc, "-cl", "7"], check=True, capture_output=True)
        with open(drc, "rb") as f:
            compressed = f.read()

    corners = 36  # the encoder splits corners with different attributes: 12 triangles x 3
    buffer = compressed + b"\x00" * (-len(compressed) % 4)
    doc = {
        "asset": {"version": "2.0", "generator": "usdcc test"},
        "extensionsUsed": ["KHR_draco_mesh_compression"],
        "extensionsRequired": ["KHR_draco_mesh_compression"],
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "DracoCube", "mesh": 0}],
        "meshes": [{"name": "DracoMesh", "primitives": [{
            "attributes": {"POSITION": 0, "TEXCOORD_0": 1, "NORMAL": 2},
            "indices": 3,
            "extensions": {"KHR_draco_mesh_compression": {
                "bufferView": 0,
                # Draco's OBJ reader numbers the attributes in this order.
                "attributes": {"POSITION": 0, "TEXCOORD_0": 1, "NORMAL": 2}}}}]}],
        # Accessors without a bufferView: the data is in the Draco stream.
        "accessors": [
            {"componentType": 5126, "count": corners, "type": "VEC3", "min": [-0.5] * 3, "max": [0.5] * 3},
            {"componentType": 5126, "count": corners, "type": "VEC2"},
            {"componentType": 5126, "count": corners, "type": "VEC3"},
            {"componentType": 5125, "count": 36, "type": "SCALAR"},
        ],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(compressed)}],
        "buffers": [{"byteLength": len(buffer)}],
    }
    js = json.dumps(doc).encode()
    js += b" " * (-len(js) % 4)
    glb = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(buffer))
    glb += struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(buffer), 0x004E4942) + buffer
    with open(os.path.join(HERE, "draco_cube.glb"), "wb") as out:
        out.write(glb)


if __name__ == "__main__":
    main()
