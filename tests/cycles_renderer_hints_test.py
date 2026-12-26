"""tools/cycles_renderer_hints.py: Cycles' render settings laid out as Blender's Render
properties are (docs/done/RENDERER_HINTS.md section 5), from cut-down copies of the four
files of Blender's source it reads. Standard library only, as the tool is: what usdcc
makes of the file it writes is tested in C++ (renderer_hints_test.cpp)."""

import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import cycles_renderer_hints as tool

INTEGRATOR = """
NODE_DEFINE(Integrator)
{
  NodeType *type = NodeType::add("integrator", create);

  SOCKET_INT(max_bounce, "Max Bounce", 7);
  SOCKET_INT(max_diffuse_bounce, "Max Diffuse Bounce", 7);
  SOCKET_FLOAT(filter_glossy, "Filter Glossy", 0.0f);
  SOCKET_FLOAT(adaptive_threshold, "Adaptive Threshold", 0.01f);
  SOCKET_BOOLEAN(use_denoise, "Use Denoiser", false);
  SOCKET_BOOLEAN(use_light_tree, "Use Light Tree", true);
  SOCKET_INT(seed, "Seed", 0);
  SOCKET_BOOLEAN(brand_new, "Brand New", false);
  SOCKET_FLOAT_ARRAY(
      jitter_values, "Jitter Values", array<float>());
  SOCKET_COLOR(tint, "Tint", zero_float3());
""" + "".join(f'  SOCKET_INT(filler_{i}, "Filler {i}", 0);\n' for i in range(14)) + """
  return type;
}
"""

SYNC = """
  integrator->set_max_bounce(get_int(cscene, "max_bounces"));
  integrator->set_max_diffuse_bounce(get_int(cscene, "diffuse_bounces"));
  integrator->set_filter_glossy((blur == 0.0f) ? 0.0f : 1.0f / get_float(cscene, "blur_glossy"));
  if (preview) {
    integrator->set_adaptive_threshold(get_float(cscene, "preview_adaptive_threshold"));
  }
  else {
    integrator->set_adaptive_threshold(get_float(cscene, "adaptive_threshold"));
  }
  integrator->set_use_denoise(denoise_params.use);
  integrator->set_use_light_tree(use_light_tree);
  integrator->set_seed(seed);
"""

UI = '''
class CyclesButtonsPanel:
    bl_context = "render"


class CYCLES_RENDER_PT_sampling(CyclesButtonsPanel, Panel):
    bl_label = "Sampling"

    def draw(self, context):
        pass


class CYCLES_RENDER_PT_sampling_viewport(CyclesButtonsPanel, Panel):
    bl_label = "Viewport"
    bl_parent_id = "CYCLES_RENDER_PT_sampling"

    def draw(self, context):
        col.prop(cscene, "preview_adaptive_threshold", text="Noise Threshold")


class CYCLES_RENDER_PT_sampling_render(CyclesButtonsPanel, Panel):
    bl_label = "Render"
    bl_parent_id = "CYCLES_RENDER_PT_sampling"

    def draw(self, context):
        col.prop(cscene, "adaptive_threshold", text="Noise Threshold")


class CYCLES_RENDER_PT_sampling_advanced(CyclesButtonsPanel, Panel):
    bl_label = "Advanced"
    bl_parent_id = "CYCLES_RENDER_PT_sampling"
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        row.prop(cscene, "seed")
        other.prop(rd, "seed")


class CYCLES_RENDER_PT_sampling_lights(CyclesButtonsPanel, Panel):
    bl_label = "Lights"
    bl_parent_id = 'CYCLES_RENDER_PT_sampling'

    def draw_header(self, context):
        self.layout.prop(cscene, "use_light_tree", text="")


class CYCLES_RENDER_PT_light_paths(CyclesButtonsPanel, Panel):
    bl_label = "Light Paths"
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        pass


class CYCLES_RENDER_PT_light_paths_max_bounces(CyclesButtonsPanel, Panel):
    bl_label = "Max Bounces"
    bl_parent_id = "CYCLES_RENDER_PT_light_paths"

    def draw(self, context):
        col.prop(cscene, "diffuse_bounces", text="Diffuse")
        col.prop(cscene, "max_bounces", text="Total")


class CYCLES_RENDER_PT_light_paths_caustics(CyclesButtonsPanel, Panel):
    bl_label = "Caustics"
    bl_parent_id = "CYCLES_RENDER_PT_light_paths"

    def draw(self, context):
        col.prop(cscene, "blur_glossy")


class CYCLES_RENDER_PT_passes(CyclesButtonsPanel, Panel):
    bl_label = "Passes"
    bl_context = "view_layer"

    def draw(self, context):
        col.prop(cscene, "seed")
'''

PROPERTIES = '''
class CyclesRenderSettings(bpy.types.PropertyGroup):
    max_bounces: IntProperty(
        name="Max Bounces",
        description="Total maximum number of bounces",
        min=0, max=1024,
        default=12,
    )
    diffuse_bounces: IntProperty(
        name="Diffuse Bounces",
        description="Maximum number of diffuse reflection bounces, "
        "bounded by total maximum",
        min=0, max=1024,
    )
    blur_glossy: FloatProperty(
        name="Filter Glossy",
        description="Blurs glossy shaders",
        min=0.0, max=10.0,
    )
    adaptive_threshold: FloatProperty(
        name="Adaptive Sampling Threshold",
        description="Noise level step to stop sampling at",
        min=0.0, max=1.0,
    )
    preview_adaptive_threshold: FloatProperty(
        name="Adaptive Sampling Threshold",
        description="Noise level step to stop sampling at, for viewport renders",
        min=0.0, max=1.0,
    )
    seed: IntProperty(name="Seed", min=-5)
'''


def generated():
    return tool.generate(INTEGRATOR, SYNC, UI, PROPERTIES, source="a test")


def group(hints, name):
    return next((entry for entry in hints["groups"] if entry["name"] == name), None)


class GenerateTests(unittest.TestCase):
    def test_the_keys_are_hdcycles_own_and_the_integrators(self):
        keys = tool.keys(INTEGRATOR)
        self.assertEqual(keys[:4], ["cycles:samples", "cycles:time_limit", "cycles:sample_offset", "cycles:integrator:max_bounce"])
        self.assertIn("cycles:integrator:brand_new", keys)
        # An array and a color aren't settings usdcc shows.
        self.assertNotIn("cycles:integrator:jitter_values", keys)
        self.assertNotIn("cycles:integrator:tint", keys)
        with self.assertRaises(ValueError):
            tool.keys("no integrator here")

    def test_a_setting_is_in_the_panel_that_shows_its_property(self):
        hints, _ = generated()
        self.assertEqual(hints["renderer"], "HdCyclesPlugin")
        self.assertEqual(hints["source"], "a test")
        # In the panel's order, not Cycles': Diffuse is drawn before Total.
        self.assertEqual(group(hints, "Light Paths:Max Bounces")["keys"],
                         ["cycles:integrator:max_diffuse_bounce", "cycles:integrator:max_bounce"])
        self.assertEqual(group(hints, "Light Paths:Caustics")["keys"], ["cycles:integrator:filter_glossy"])
        # A header's property counts, and a socket named as its property when sync.cpp sets it from a local.
        self.assertEqual(group(hints, "Sampling:Lights")["keys"], ["cycles:integrator:use_light_tree"])
        # Another owner's property of the same name doesn't, nor a panel of another tab.
        self.assertEqual(group(hints, "Sampling:Advanced")["keys"][0], "cycles:integrator:seed")
        self.assertIsNone(group(hints, "Passes"))

    def test_viewport_and_render_panels_are_their_parent(self):
        hints, _ = generated()
        self.assertEqual(group(hints, "Sampling")["keys"],
                         ["cycles:samples", "cycles:time_limit", "cycles:integrator:adaptive_threshold"])
        self.assertIsNone(group(hints, "Sampling:Render"))
        self.assertIsNone(group(hints, "Sampling:Viewport"))
        # The final render's property, not the viewport's.
        self.assertEqual(hints["settings"]["cycles:integrator:adaptive_threshold"]["help"], "Noise level step to stop sampling at")

    def test_groups_are_in_blenders_order_and_folded_as_there(self):
        hints, _ = generated()
        names = [entry["name"] for entry in hints["groups"]]
        # Sample Subset and Denoise aren't panels of this Blender: each is after the groups it is beside.
        self.assertEqual(names, ["Sampling", "Sampling:Advanced", "Sampling:Advanced:Sample Subset", "Sampling:Lights",
                                 "Sampling:Denoise", "Light Paths:Max Bounces", "Light Paths:Caustics"])
        self.assertNotIn("expanded", group(hints, "Sampling"))
        # A panel inside another keeps Blender's closed start.
        self.assertIs(group(hints, "Sampling:Advanced")["expanded"], False)
        self.assertNotIn("expanded", group(hints, "Light Paths:Max Bounces"))
        # One inside no other doesn't: usdcc opens those, so Light Paths, which Blender
        # closes and which only holds panels, isn't listed at all.
        self.assertIsNone(group(hints, "Light Paths"))
        self.assertFalse([entry["name"] for entry in hints["groups"] if ":" not in entry["name"] and "expanded" in entry])

    def test_help_and_range_come_from_the_property(self):
        hints, _ = generated()
        self.assertEqual(hints["settings"]["cycles:integrator:max_bounce"],
                         {"help": "Total maximum number of bounces", "min": 0, "max": 1024})
        # A description in two pieces is one text.
        self.assertEqual(hints["settings"]["cycles:integrator:max_diffuse_bounce"]["help"],
                         "Maximum number of diffuse reflection bounces, bounded by total maximum")
        # No range where sync.cpp changes the value on its way, or sets the socket from a local.
        self.assertEqual(hints["settings"]["cycles:integrator:filter_glossy"], {"help": "Blurs glossy shaders"})
        self.assertNotIn("cycles:integrator:seed", hints["settings"])

    def test_what_blender_has_no_property_for_is_placed_by_hand_or_reported(self):
        hints, report = generated()
        self.assertEqual(group(hints, "Sampling:Denoise")["keys"], ["cycles:integrator:use_denoise"])
        self.assertIn("use_denoise", report["by_hand"])
        self.assertIn("brand_new", report["ungrouped"])
        self.assertFalse(any("brand_new" in key for entry in hints["groups"] for key in entry["keys"]))


class DriftTests(unittest.TestCase):
    def test_what_the_hints_and_a_list_of_keys_dont_agree_on(self):
        hints = {"groups": [{"name": "A", "keys": ["x:one", "x:t*"]}, {"name": "B", "keys": ["x:gone"]}],
                 "settings": {"x:one": {}, "x:old": {}}}
        self.assertEqual(tool.drift(hints, ["x:one", "x:two", "x:new"]),
                         {"ungrouped": ["x:new"], "unused": ["B: x:gone", "settings: x:old"]})

    def test_the_shipped_hints_name_the_keys_they_were_written_for(self):
        hints = json.loads(tool.HINTS.read_text(encoding="utf-8"))
        listed = json.loads(tool.KEYS.read_text(encoding="utf-8"))["keys"]
        self.assertEqual(tool.drift(hints, listed), {"ungrouped": [], "unused": []})
        # Every socket BY_HAND places is one Cycles has: a name that went would sit there unseen.
        self.assertEqual([name for name in tool.BY_HAND if tool.PREFIX + name not in listed], [])


if __name__ == "__main__":
    unittest.main()
