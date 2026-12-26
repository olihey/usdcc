"""Writes test_data/formats/textured_cube.glb, the textured PBR cube the import tests use
(docs/in-progress/MESH_IMPORT.md §11): one mesh, one material with base colour, normal and
metallic-roughness textures embedded in the file (the base colour is its emissive texture
too), and checker.png, the base colour as a file of its own for textured_triangle.obj and
two_materials.fbx. Only the standard library, so no sample asset's licence needs reading.

    python3 test_data/formats/make_textured_cube.py
"""

import json
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963
FLOAT, UNSIGNED_SHORT = 5126, 5123


def png(width, height, pixel):
    raw = b"".join(b"\x00" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


IMAGES = {
    "base": png(8, 8, lambda x, y: (200, 40, 40) if (x + y) % 2 else (240, 220, 200)),
    "normal": png(4, 4, lambda x, y: (128, 128, 255)),
    "mr": png(4, 4, lambda x, y: (0, 140, 255)),
}


def cube():
    """A unit cube, four corners per face, with normals and UVs."""
    faces = [((1, 0, 0), (0, 0, -1)), ((-1, 0, 0), (0, 0, 1)), ((0, 1, 0), (1, 0, 0)),
             ((0, -1, 0), (1, 0, 0)), ((0, 0, 1), (1, 0, 0)), ((0, 0, -1), (-1, 0, 0))]
    positions, normals, uvs, indices = [], [], [], []
    for n, t in faces:
        b = (n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0])
        first = len(positions)
        for s, r in [(-1, -1), (1, -1), (1, 1), (-1, 1)]:
            positions.append(tuple(0.5 * (n[i] + s * t[i] + r * b[i]) for i in range(3)))
            normals.append(n)
            uvs.append(((s + 1) / 2, (1 - r) / 2))
        indices += [first, first + 1, first + 2, first, first + 2, first + 3]
    return positions, normals, uvs, indices


def glb():
    positions, normals, uvs, indices = cube()
    buffer = bytearray()
    views = []

    def add(data, target=None):
        buffer.extend(b"\x00" * (-len(buffer) % 4))
        view = {"buffer": 0, "byteOffset": len(buffer), "byteLength": len(data)}
        if target:
            view["target"] = target
        views.append(view)
        buffer.extend(data)
        return len(views) - 1

    position_view = add(b"".join(struct.pack("<3f", *p) for p in positions), ARRAY_BUFFER)
    normal_view = add(b"".join(struct.pack("<3f", *n) for n in normals), ARRAY_BUFFER)
    uv_view = add(b"".join(struct.pack("<2f", *uv) for uv in uvs), ARRAY_BUFFER)
    index_view = add(b"".join(struct.pack("<H", i) for i in indices), ELEMENT_ARRAY_BUFFER)
    images = [{"name": name, "mimeType": "image/png", "bufferView": add(data)} for name, data in IMAGES.items()]
    buffer.extend(b"\x00" * (-len(buffer) % 4))

    count = len(positions)
    doc = {
        "asset": {"version": "2.0", "generator": "usdcc test"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "TestCube", "mesh": 0, "translation": [0, 0.5, 0]}],
        "meshes": [{"name": "CubeMesh", "primitives": [
            {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}],
        "materials": [{
            "name": "Checker",
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 2}},
            "normalTexture": {"index": 1},
            "emissiveTexture": {"index": 0},
            "emissiveFactor": [1, 1, 1],
        }],
        "textures": [{"source": 0}, {"source": 1}, {"source": 2}],
        "images": images,
        "accessors": [
            {"bufferView": position_view, "componentType": FLOAT, "count": count, "type": "VEC3",
             "min": [-0.5] * 3, "max": [0.5] * 3},
            {"bufferView": normal_view, "componentType": FLOAT, "count": count, "type": "VEC3"},
            {"bufferView": uv_view, "componentType": FLOAT, "count": count, "type": "VEC2"},
            {"bufferView": index_view, "componentType": UNSIGNED_SHORT, "count": len(indices), "type": "SCALAR"},
        ],
        "bufferViews": views,
        "buffers": [{"byteLength": len(buffer)}],
    }
    js = json.dumps(doc).encode()
    js += b" " * (-len(js) % 4)
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(buffer))
    return out + struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(buffer), 0x004E4942) + bytes(buffer)


def main():
    with open(os.path.join(HERE, "textured_cube.glb"), "wb") as out:
        out.write(glb())
    with open(os.path.join(HERE, "checker.png"), "wb") as out:
        out.write(IMAGES["base"])


if __name__ == "__main__":
    main()
