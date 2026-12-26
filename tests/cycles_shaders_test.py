"""tools/cycles_shaders.py: Cycles' shader node types, as usdcc_cycles_nodes writes them,
into USD shader definitions (docs/done/CYCLES_NODES.md section 3). Standard library only, as
the tool is: what Sdr makes of the file is tested in C++ (shader_node_catalog_test.cpp)."""

import copy
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import cycles_shaders

FIXTURE = ROOT / "test_data" / "cycles" / "cycles_nodes.json"
DEFINITIONS = ROOT / "test_data" / "cycles" / "cycles_shaders.usda"
SCENE = ROOT / "test_data" / "cycles" / "nodes.usda"


def nodes():
    return json.loads(FIXTURE.read_text(encoding="utf-8"))


def shader_block(text, name):
    found = re.search(r'def Shader "' + re.escape(name) + r'" \([\s\S]*?\n}\n', text)
    return found.group(0) if found else ""


def properties(block):
    """{name: type} of a shader's inputs: and outputs:."""
    return {name: kind for kind, name in re.findall(r"^\s+(?:uniform )?(\S+) ((?:inputs|outputs):\w+)", block, re.MULTILINE)}


class Generate(unittest.TestCase):
    def setUp(self):
        self.text, self.identifiers, self.report = cycles_shaders.generate(nodes(), "3eb35f8")

    def test_which_nodes(self):
        self.assertIn("cycles:principled_bsdf", self.identifiers)
        self.assertIn("cycles:background_shader", self.identifiers, "the profile hides it, not the file")
        self.assertNotIn("cycles:output", self.identifiers, "a graph makes its own output")
        self.assertFalse(any(i.startswith("cycles:convert_") for i in self.identifiers), "and its conversions")
        self.assertEqual(self.report["ungrouped"], [])

    def test_shader(self):
        block = shader_block(self.text, "principled_bsdf")
        self.assertIn('uniform token info:id = "cycles:principled_bsdf"', block)
        self.assertIn("uniform asset info:cycles:sourceAsset = @./cycles_shaders.usda@", block)
        self.assertIn('string label = "Principled BSDF"', block)
        self.assertIn('string role = "Shader"', block)
        self.assertIn('string usdccContext = "surface"', block)
        self.assertIn("color3f inputs:base_color = (0.8, 0.8, 0.8)", block)

    def test_names(self):
        found = properties(shader_block(self.text, "principled_bsdf"))
        self.assertEqual(found.get("outputs:BSDF"), "token", "a closure output by its UI name")
        found = properties(shader_block(self.text, "emission"))
        self.assertEqual(found.get("outputs:Emission"), "token", "even where its name is lower case")
        found = properties(shader_block(self.text, "math"))
        self.assertEqual(found.get("outputs:value"), "float", "anything else by its name")
        self.assertEqual(found.get("inputs:value1"), "float", "an input by its name")

    def test_output_named_unlike_its_ui_name(self):
        description = nodes()
        math = next(node for node in description["nodes"] if node["name"] == "math")
        math["outputs"].append({"name": "is_camera_ray", "ui_name": "Is Camera Ray", "type": "float"})
        text, _, _ = cycles_shaders.generate(description)
        self.assertIn("float outputs:is_camera_ray", shader_block(text, "math"), "hdCycles connects by name")

    def test_closure_named_unlike_its_ui_name_fails(self):
        description = nodes()
        emission = next(node for node in description["nodes"] if node["name"] == "emission")
        emission["outputs"][0]["ui_name"] = "Light"
        with self.assertRaises(ValueError):
            cycles_shaders.generate(description)

    def test_enum(self):
        block = shader_block(self.text, "math")
        self.assertIn('uniform token inputs:math_type = "add"', block)
        self.assertIn('connectability = "interfaceOnly"', block)
        options = re.search(r'string options = "([^"]*)"', block).group(1).split("|")
        self.assertEqual(options[:3], ["add", "subtract", "multiply"], "in Cycles' order")

    def test_file_and_default_link(self):
        block = shader_block(self.text, "image_texture")
        self.assertIn("uniform asset inputs:filename", block, "a file name is an asset")
        found = properties(block)
        self.assertEqual(found.get("inputs:vector"), "point3f")
        self.assertIn('string help = "Unconnected: the UV map."', block)
        self.assertNotIn("tex_mapping", block)
        self.assertTrue(any(entry.startswith("image_texture.tex_mapping.") for entry in self.report["skipped"]))

    def test_internal_sockets_left_out(self):
        self.assertNotIn("surface_mix_weight", self.text)

    def test_contexts(self):
        self.assertIn('string usdccContext = "pattern"', shader_block(self.text, "noise_texture"))
        self.assertIn('string usdccContext = "displacement"', shader_block(self.text, "displacement"))
        self.assertIn('string usdccContext = "surface"', shader_block(self.text, "mix_closure"))

    def test_labels(self):
        self.assertEqual(cycles_shaders.label_of("mix_closure"), "Mix Shader")
        self.assertEqual(cycles_shaders.label_of("principled_bsdf"), "Principled BSDF")
        self.assertEqual(cycles_shaders.label_of("combine_xyz"), "Combine XYZ")
        self.assertEqual(cycles_shaders.label_of("noise_texture"), "Noise Texture")

    def test_values(self):
        self.assertEqual(cycles_shaders._value("float", "float", 0.800000011920929), "0.8")
        self.assertEqual(cycles_shaders._value("float", "float", 3.4e38), "inf")
        self.assertEqual(cycles_shaders._value("int", "uint", 4), "4")
        self.assertIsNone(cycles_shaders._value("float[]", "array_float", [1.0]))
        identity = [[1, 0, 0, 5], [0, 1, 0, 6], [0, 0, 1, 7]]
        self.assertEqual(cycles_shaders._value("matrix4d", "transform", identity),
                         "((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (5, 6, 7, 1))", "USD's row vectors: translation last")

    def test_wrong_format(self):
        description = copy.deepcopy(nodes())
        description["format"] = 99
        with self.assertRaises(ValueError):
            cycles_shaders.generate(description)

    def test_summary(self):
        lines = cycles_shaders.summary(["a.tex_mapping.x (not a USD name)", "b.tex_mapping.x (not a USD name)", "c.y (uint64)"])
        self.assertEqual(lines, ["tex_mapping.x (not a USD name) on 2 nodes", "y (uint64) on 1 node"])


class Files(unittest.TestCase):
    def test_fixture_is_what_the_tool_writes(self):
        """test_data's definitions are the tool's output for test_data's JSON, so the C++
        tests read what a pack has."""
        with tempfile.TemporaryDirectory() as folder:
            written = Path(folder) / "cycles_shaders.usda"
            cycles_shaders.write(FIXTURE, written, "3eb35f8")
            self.assertEqual(written.read_text(encoding="utf-8"), DEFINITIONS.read_text(encoding="utf-8"),
                             "run: python tools/cycles_shaders.py test_data/cycles/cycles_nodes.json "
                             "test_data/cycles/cycles_shaders.usda 3eb35f8")

    def test_check_scene_uses_defined_names(self):
        """Every input and output test_data/cycles/nodes.usda sets is in the definitions,
        with its type: the pack's render check and the generator can't drift apart."""
        definitions = DEFINITIONS.read_text(encoding="utf-8")
        scene = SCENE.read_text(encoding="utf-8")
        used = re.findall(r'info:id = "cycles:(\w+)"([\s\S]*?)\n            }', scene)
        self.assertGreaterEqual(len(used), 6)
        for node, body in used:
            defined = properties(shader_block(definitions, node))
            for name, kind in properties(body).items():
                self.assertEqual(defined.get(name), kind, f"{node}.{name}")


if __name__ == "__main__":
    unittest.main()
