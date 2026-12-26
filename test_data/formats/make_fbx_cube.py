"""Writes test_data/formats/two_materials.fbx, an ASCII FBX 7.4 cube for the FBX tests
(docs/in-progress/MESH_IMPORT.md §8.1): Z-up in centimetres, as 3ds Max writes it, one node moved up,
two Phong materials on three faces each. "Checker" has checker.png, the file beside it, as
its diffuse texture; "Painted" has an image embedded in the FBX, painted.png, which exists
nowhere else. Standard library only:

    python3 test_data/formats/make_fbx_cube.py
"""

import base64
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))


def png(width, height, pixel):
    raw = b"".join(b"\x00" + b"".join(bytes(pixel(x, y)) for x in range(width)) for y in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def numbers(values):
    return ",".join(f"{v:g}" for v in values)


def main():
    # A 100 cm cube (Z-up), its faces as quads; FBX ends each polygon with -(index + 1).
    s = 50
    positions = [(-s, -s, -s), (s, -s, -s), (s, s, -s), (-s, s, -s), (-s, -s, s), (s, -s, s), (s, s, s), (-s, s, s)]
    faces = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    normals = [(0, 0, -1), (0, 0, 1), (0, -1, 0), (1, 0, 0), (0, 1, 0), (-1, 0, 0)]
    indices = []
    for face in faces:
        indices += list(face[:-1]) + [-(face[-1] + 1)]
    corner_normals = [c for n in normals for c in n * 4]
    uvs = [0, 0, 1, 0, 1, 1, 0, 1]
    uv_index = [0, 1, 2, 3] * 6
    face_materials = [0, 0, 0, 1, 1, 1]
    painted = base64.b64encode(png(4, 4, lambda x, y: (40, 90, 200) if (x + y) % 2 else (230, 230, 60))).decode()

    fbx = f'''; FBX 7.4.0 project file
FBXHeaderExtension:  {{
	FBXHeaderVersion: 1003
	FBXVersion: 7400
	Creator: "usdcc test_data/formats/make_fbx_cube.py"
}}
GlobalSettings:  {{
	Version: 1000
	Properties70:  {{
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}}
}}
Objects:  {{
	Geometry: 1000, "Geometry::CubeMesh", "Mesh" {{
		Vertices: *{len(positions) * 3} {{
			a: {numbers(c for p in positions for c in p)}
		}}
		PolygonVertexIndex: *{len(indices)} {{
			a: {numbers(indices)}
		}}
		GeometryVersion: 124
		LayerElementNormal: 0 {{
			Version: 101
			Name: ""
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "Direct"
			Normals: *{len(corner_normals)} {{
				a: {numbers(corner_normals)}
			}}
		}}
		LayerElementUV: 0 {{
			Version: 101
			Name: "UVMap"
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "IndexToDirect"
			UV: *{len(uvs)} {{
				a: {numbers(uvs)}
			}}
			UVIndex: *{len(uv_index)} {{
				a: {numbers(uv_index)}
			}}
		}}
		LayerElementMaterial: 0 {{
			Version: 101
			Name: ""
			MappingInformationType: "ByPolygon"
			ReferenceInformationType: "IndexToDirect"
			Materials: *{len(face_materials)} {{
				a: {numbers(face_materials)}
			}}
		}}
		Layer: 0 {{
			Version: 100
			LayerElement:  {{
				Type: "LayerElementNormal"
				TypedIndex: 0
			}}
			LayerElement:  {{
				Type: "LayerElementUV"
				TypedIndex: 0
			}}
			LayerElement:  {{
				Type: "LayerElementMaterial"
				TypedIndex: 0
			}}
		}}
	}}
	Model: 2000, "Model::Cube", "Mesh" {{
		Version: 232
		Properties70:  {{
			P: "Lcl Translation", "Lcl Translation", "", "A",0,0,50
		}}
		Shading: T
		Culling: "CullingOff"
	}}
	Material: 3000, "Material::Checker", "" {{
		Version: 102
		ShadingModel: "phong"
		MultiLayer: 0
		Properties70:  {{
			P: "DiffuseColor", "Color", "", "A",1,1,1
		}}
	}}
	Material: 3001, "Material::Painted", "" {{
		Version: 102
		ShadingModel: "phong"
		MultiLayer: 0
		Properties70:  {{
			P: "DiffuseColor", "Color", "", "A",1,1,1
		}}
	}}
	Video: 4000, "Video::checker", "Clip" {{
		Type: "Clip"
		Properties70:  {{
			P: "Path", "KString", "XRefUrl", "", "checker.png"
		}}
		UseMipMap: 0
		Filename: "checker.png"
		RelativeFilename: "checker.png"
	}}
	Video: 4001, "Video::painted", "Clip" {{
		Type: "Clip"
		Properties70:  {{
			P: "Path", "KString", "XRefUrl", "", "painted.png"
		}}
		UseMipMap: 0
		Filename: "painted.png"
		RelativeFilename: "painted.png"
		Content: , "{painted}"
	}}
	Texture: 5000, "Texture::checker", "" {{
		Type: "TextureVideoClip"
		Version: 202
		TextureName: "Texture::checker"
		Media: "Video::checker"
		FileName: "checker.png"
		RelativeFilename: "checker.png"
	}}
	Texture: 5001, "Texture::painted", "" {{
		Type: "TextureVideoClip"
		Version: 202
		TextureName: "Texture::painted"
		Media: "Video::painted"
		FileName: "painted.png"
		RelativeFilename: "painted.png"
	}}
}}
Connections:  {{
	C: "OO",2000,0
	C: "OO",1000,2000
	C: "OO",3000,2000
	C: "OO",3001,2000
	C: "OO",4000,5000
	C: "OO",4001,5001
	C: "OP",5000,3000, "DiffuseColor"
	C: "OP",5001,3001, "DiffuseColor"
}}
'''
    with open(os.path.join(HERE, "two_materials.fbx"), "w", newline="\n") as out:
        out.write(fbx)


if __name__ == "__main__":
    main()
