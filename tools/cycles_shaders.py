"""Cycles' shader nodes as USD shader definitions, for the Material Editor
(docs/done/CYCLES_NODES.md section 3).

deps/usd-plugins/cycles.py builds usdcc_cycles_nodes inside Cycles' own build
(deps/usd-plugins/cycles/), which writes every ccl::NodeType of kind SHADER as JSON.
generate() turns that into cycles_shaders.usda, written as usdShaders' shaderDefs.usda
is, and the pack ships it in plugin/usd/hdCycles/resources, where usdcc registers it
with Sdr (enableCycles(), shader_node_catalog.cpp).

How the names are chosen follows what hdCycles reads (src/hydra/material.cpp):

- an input is inputs:<socket name>: hdCycles sets a value by name or UI name, but
  connects by name only;
- an output that isn't a closure is outputs:<socket name>, for the same reason;
- a closure output is outputs:<socket UI name> ("BSDF", "Emission"): a terminal finds
  its output by the UI name, exactly, and between nodes the name matches it when case
  is ignored, which generate() checks.

Standard library only. As a program, it turns a JSON file into the .usda:

    python tools/cycles_shaders.py nodes.json cycles_shaders.usda
"""

from __future__ import annotations

import json
import math
import re
import sys
from pathlib import Path

SYSTEM = "cycles"
PREFIX = SYSTEM + ":"
FILE_NAME = "cycles_shaders.usda"
FORMAT = 1  # what the JSON's "format" must be

# What a graph makes for itself, which nobody adds by hand.
SKIPPED_NODES = {"output", "mix_closure_weight"}
SKIPPED_NODE_PREFIXES = ("convert_",)

# Cycles socket type: USD type. Others (uint64, node, array_node) are left out.
TYPES = {
    "boolean": "bool",
    "float": "float",
    "int": "int",
    "uint": "int",
    "color": "color3f",
    "vector": "vector3f",
    "point": "point3f",
    "normal": "normal3f",
    "point2": "float2",
    "closure": "token",
    "string": "string",
    "enum": "token",
    "transform": "matrix4d",
    "array_boolean": "bool[]",
    "array_float": "float[]",
    "array_int": "int[]",
    "array_color": "color3f[]",
    "array_vector": "vector3f[]",
    "array_point": "point3f[]",
    "array_normal": "normal3f[]",
    "array_point2": "float2[]",
    "array_string": "string[]",
    "array_transform": "matrix4d[]",
}

# String sockets that name a file.
ASSET_INPUTS = {"filename"}

# The palette group of each node, as Blender's Add menu has them. Written into the file
# as each node's role, so usdcc's profile needs no table of its own. A node missing
# here goes to "Other", and generate() reports it, so a Cycles update shows what's new.
GROUPS = {
    "Shader": ["add_closure", "background_shader", "diffuse_bsdf", "emission", "glass_bsdf", "glossy_bsdf",
               "hair_bsdf", "holdout", "metallic_bsdf", "mix_closure", "principled_bsdf", "principled_hair_bsdf",
               "ray_portal_bsdf", "refraction_bsdf", "sheen_bsdf", "subsurface_scattering", "toon_bsdf",
               "translucent_bsdf", "transparent_bsdf"],
    "Volume": ["absorption_volume", "principled_volume", "scatter_volume", "volume_coefficients", "volume_info"],
    "Input": ["ambient_occlusion", "attribute", "bevel", "camera_info", "color", "fresnel", "geometry", "hair_info",
              "layer_weight", "light_path", "object_info", "particle_info", "point_info", "raycast", "scene_time",
              "tangent", "texture_coordinate", "uvmap", "value", "vertex_color", "wireframe"],
    "Texture": ["brick_texture", "checker_texture", "environment_texture", "gabor_texture", "gradient_texture",
                "ies_light", "image_texture", "magic_texture", "noise_texture", "sky_texture", "voronoi_texture",
                "wave_texture", "white_noise_texture"],
    "Color": ["brightness_contrast", "gamma", "hsv", "invert", "light_falloff", "mix", "mix_color", "rgb_curves"],
    "Vector": ["bump", "displacement", "mapping", "normal", "normal_map", "radial_tiling", "set_normal",
               "vector_curves", "vector_displacement", "vector_rotate", "vector_transform"],
    "Converter": ["blackbody", "boolean_math", "clamp", "combine_color", "combine_xyz", "float_curve",
                  "get_vector_component", "integer_math", "map_range", "math", "mix_float", "mix_vector",
                  "mix_vector_non_uniform", "rgb_ramp", "rgb_to_bw", "separate_color", "separate_xyz",
                  "vector_map_range", "vector_math", "wavelength"],
    "Output": ["aov_output"],
}
GROUP_OF = {node: group for group, nodes in GROUPS.items() for node in nodes}

# Blender's names, where the words of the node type don't read as them.
LABELS = {
    "add_closure": "Add Shader",
    "mix_closure": "Mix Shader",
    "background_shader": "Background",
    "rgb_ramp": "Color Ramp",
    "hsv": "Hue/Saturation/Value",
    "rgb_to_bw": "RGB to BW",
    "color": "RGB",
    "uvmap": "UV Map",
    "invert": "Invert Color",
    "hair_info": "Curves Info",
    "vertex_color": "Color Attribute",
    "ies_light": "IES Texture",
    "mix": "Mix (Legacy)",
    "mix_vector_non_uniform": "Mix Vector (Non-Uniform)",
    "aov_output": "AOV Output",
    "brightness_contrast": "Brightness/Contrast",
}
# Words written in capitals.
ACRONYMS = {"bsdf": "BSDF", "rgb": "RGB", "xyz": "XYZ", "uv": "UV", "aov": "AOV", "hsv": "HSV", "bw": "BW", "ies": "IES"}

# What an unconnected input with a default link uses instead (SocketType::LINK_*).
DEFAULT_LINKS = [
    ("LINK_TEXTURE_GENERATED", "generated texture coordinates"),
    ("LINK_TEXTURE_UV", "the UV map"),
    ("LINK_TEXTURE_NORMAL", "the object-space normal"),
    ("LINK_TEXTURE_INCOMING", "the incoming direction"),
    ("LINK_INCOMING", "the incoming direction"),
    ("LINK_NORMAL", "the shading normal"),
    ("LINK_POSITION", "the position"),
    ("LINK_TANGENT", "the tangent"),
]

_NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


def label_of(node):
    """A node type's name as Blender writes it: "principled_bsdf" is "Principled BSDF"."""
    if node in LABELS:
        return LABELS[node]
    return " ".join(ACRONYMS.get(word, word.capitalize()) for word in node.split("_") if word)


def group_of(node):
    return GROUP_OF.get(node, "Other")


def wanted_node(name):
    return _NAME.match(name) is not None and name not in SKIPPED_NODES and not name.startswith(SKIPPED_NODE_PREFIXES)


def generate(description, version=""):
    """The text of cycles_shaders.usda for `description`, usdcc_cycles_nodes' JSON as a
    dict. Returns (text, identifiers, report): report is {"ungrouped": [node, ...],
    "skipped": ["node.socket (why)", ...]}. Raises ValueError where hdCycles couldn't
    read what this would write (a closure output whose name and UI name differ)."""
    if description.get("format") != FORMAT:
        raise ValueError(f"usdcc_cycles_nodes wrote format {description.get('format')}, not {FORMAT}")
    flags = description.get("flags", {})
    source = f"Cycles {version}" if version else "Cycles"
    doc = f'    doc = """Cycles shader nodes for usdcc, from {source}\'s ccl::NodeType (tools/cycles_shaders.py)."""'
    lines = ["#usda 1.0", "(", doc, ")", ""]
    identifiers, ungrouped, skipped = [], [], []
    for node in sorted(description.get("nodes", ()), key=lambda item: item["name"]):
        name = node["name"]
        if not wanted_node(name):
            continue
        if name not in GROUP_OF:
            ungrouped.append(name)
        lines += _shader(node, flags, skipped)
        identifiers.append(PREFIX + name)
    return "\n".join(lines) + "\n", identifiers, {"ungrouped": ungrouped, "skipped": skipped}


def context_of(node):
    """The node's context, which usdcc's palette sorts by first and colours nodes by:
    "surface" for a shader (a closure output), "volume" for a volume shader,
    "displacement" for the displacement nodes, else "pattern". Sdr's parser gives every
    .usda node the context "usda", so it's written as sdrMetadata, which usdcc reads
    (shaderContextOf())."""
    name = node["name"]
    if name in ("displacement", "vector_displacement"):
        return "displacement"
    if any(output.get("type") == "closure" for output in node.get("outputs", ())):
        return "volume" if group_of(name) == "Volume" else "surface"
    return "pattern"


def _shader(node, flags, skipped):
    name = node["name"]
    metadata = {"role": group_of(name), "label": label_of(name), "usdccContext": context_of(node)}
    lines = [f'def Shader "{name}" (', "    sdrMetadata = {"]
    lines += [f"        string {key} = {_string(value)}" for key, value in sorted(metadata.items())]
    lines += ["    }", ")", "{",
              f'    uniform token info:id = "{PREFIX}{name}"',
              '    uniform token info:implementationSource = "sourceAsset"',
              f"    uniform asset info:{SYSTEM}:sourceAsset = @./{FILE_NAME}@"]
    seen = set()
    for socket in node.get("inputs", ()):
        lines += _input(name, socket, flags, skipped, seen)
    for socket in node.get("outputs", ()):
        lines += _output(name, socket, skipped, seen)
    lines += ["}", ""]
    return lines


def _input(node, socket, flags, skipped, seen):
    name, kind = socket["name"], socket["type"]
    socket_flags = int(socket.get("flags", 0))
    if socket_flags & int(flags.get("INTERNAL", 0b1100)):
        return []  # Cycles' own plumbing (surface_mix_weight)
    if not _NAME.match(name):
        skipped.append(f"{node}.{name} (not a USD name)")
        return []
    if kind not in TYPES:
        skipped.append(f"{node}.{name} ({kind})")
        return []
    if name in seen:
        skipped.append(f"{node}.{name} (twice)")
        return []
    seen.add(name)
    usd_type = TYPES[kind]
    if kind == "string" and name in ASSET_INPUTS:
        usd_type = "asset"
    connectable = bool(socket_flags & int(flags.get("LINKABLE", 1)))
    value = _value(usd_type, kind, socket.get("default"))
    variability = "" if connectable else "uniform "
    assigned = "" if value is None else " = " + value
    head = f"    {variability}{usd_type} inputs:{name}{assigned}"
    body = []
    if not connectable:
        body.append('        connectability = "interfaceOnly"')
    metadata = {}
    ui_name = (socket.get("ui_name") or "").strip()
    if ui_name and ui_name != name:
        metadata["label"] = ui_name
    if kind == "enum" and socket.get("enum"):
        metadata["options"] = "|".join(str(option[0]) for option in socket["enum"])
    links = [text for flag, text in DEFAULT_LINKS if socket_flags & int(flags.get(flag, 0))]
    if links:
        metadata["help"] = "Unconnected: " + links[0] + "."
    if metadata:
        body.append("        sdrMetadata = {")
        body += [f"            string {key} = {_string(text)}" for key, text in sorted(metadata.items())]
        body.append("        }")
    if not body:
        return [head]
    return [head + " ("] + body + ["    )"]


def _output(node, socket, skipped, seen):
    kind = socket["type"]
    if kind == "closure":
        name = socket.get("ui_name") or socket["name"]
        if name.lower() != socket["name"].lower():
            raise ValueError(f"{node}'s closure output {socket['name']!r} has the UI name {name!r}: hdCycles connects "
                             "outputs by name and terminals by UI name, so no USD name would do for both")
    else:
        name = socket["name"]
    if not _NAME.match(name):
        skipped.append(f"{node}.{name} (output, not a USD name)")
        return []
    if kind not in TYPES or TYPES[kind].endswith("[]"):
        skipped.append(f"{node}.{name} (output, {kind})")
        return []
    if "out:" + name in seen:
        skipped.append(f"{node}.{name} (output, twice)")
        return []
    seen.add("out:" + name)
    return [f"    {TYPES[kind]} outputs:{name}"]


def _value(usd_type, kind, default):
    """`default` written as a USD value of `usd_type`, or None for none."""
    if default is None or usd_type.endswith("[]"):
        return None
    try:
        if usd_type == "bool":
            return "true" if default else "false"
        if usd_type == "int":
            return str(int(default))
        if usd_type == "float":
            return _number(default)
        if usd_type in ("color3f", "vector3f", "point3f", "normal3f"):
            return "({})".format(", ".join(_number(v) for v in list(default)[:3]))
        if usd_type == "float2":
            return "({})".format(", ".join(_number(v) for v in list(default)[:2]))
        if usd_type == "token":
            return _string(str(default)) if kind == "enum" and default != "" else None
        if usd_type == "string":
            return _string(str(default))
        if usd_type == "asset":
            return "@{}@".format(str(default).replace("@", "")) if default else None
        if usd_type == "matrix4d":
            rows = [list(row) for row in default]  # three rows of four, row-major
            if len(rows) != 3 or any(len(row) != 4 for row in rows):
                return None
            # Cycles' Transform maps a column vector; USD's matrices a row vector.
            columns = [[rows[r][c] for r in range(3)] + [0.0 if c < 3 else 1.0] for c in range(4)]
            return "({})".format(", ".join("({})".format(", ".join(_number(v) for v in column)) for column in columns))
    except (TypeError, ValueError):
        return None
    return None


def _number(value):
    number = float(value)
    if math.isnan(number):
        raise ValueError("nan")
    if math.isinf(number) or abs(number) >= 1e38:
        return "inf" if number > 0 else "-inf"
    if number == int(number) and abs(number) < 1e15:
        return str(int(number))
    # Cycles' values are single precision: 0.8 rather than 0.800000012.
    return format(number, ".7g")


def _string(text):
    return json.dumps(text, ensure_ascii=False)


def summary(skipped):
    """generate()'s "skipped" list made short: each socket once, with how many nodes
    have it ("tex_mapping.translation (not a USD name) on 13 nodes")."""
    counts = {}
    for entry in skipped:
        node, _, rest = entry.partition(".")
        counts.setdefault(rest, []).append(node)
    return [f"{rest} on {len(nodes)} node{'s' if len(nodes) > 1 else ''}"
            for rest, nodes in sorted(counts.items())]


def write(json_file, usda_file, version=""):
    """Reads usdcc_cycles_nodes' JSON and writes the .usda. Returns (identifiers, report)."""
    description = json.loads(Path(json_file).read_text(encoding="utf-8"))
    text, identifiers, report = generate(description, version)
    Path(usda_file).write_text(text, encoding="utf-8", newline="\n")
    return identifiers, report


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2
    identifiers, report = write(argv[1], argv[2], argv[3] if len(argv) == 4 else "")
    print(f"{len(identifiers)} Cycles shader nodes in {argv[2]}")
    if report["ungrouped"]:
        print("In no group (Other): " + ", ".join(report["ungrouped"]))
    if report["skipped"]:
        print("Left out: " + "; ".join(summary(report["skipped"])))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
