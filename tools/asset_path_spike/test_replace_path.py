"""Cases for the replace_path spike. `python -m unittest test_replace_path -v` with usd-core."""

import os
import tempfile
import textwrap
import unittest

from pxr import Pcp, Sdf, Usd

import replace_path as rp


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write("#usda 1.0\n" + textwrap.dedent(text))


class Fixture(unittest.TestCase):
    """A shot with a sublayer, a pinned library item in two revisions, and a texture."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        d = self.dir
        for rev, colour in (("12", "red"), ("14", "blue")):
            write(f"{d}/lib/Crate@{rev}/Crate.usda", f"""
                (defaultPrim = "Crate")
                def Xform "Crate" {{
                    asset tex = @./wood_{colour}.png@
                    def "Inner" (prepend references = @@@../Bolt@1/Bolt.usda@@@) {{}}
                }}
            """)
        write(f"{d}/lib/Bolt@1/Bolt.usda", '(defaultPrim = "Bolt")\ndef "Bolt" {\n    custom string v = "1"\n}\n')
        write(f"{d}/lib/Bolt@2/Bolt.usda", '(defaultPrim = "Bolt")\ndef "Bolt" {\n    custom string v = "2"\n}\n')
        write(f"{d}/shot/lighting@3.usda", 'over "World" {\n    custom string from = "lighting@3"\n}\n')
        write(f"{d}/shot/lighting@4.usda", 'over "World" {\n    custom string from = "lighting@4"\n}\n')
        write(f"{d}/shot/anim.usda", """
            over "World" {
                over "Crate" (prepend references = @@@../lib/Crate@12/Crate.usda@@@) {}
            }
        """)
        write(f"{d}/shot/shot.usda", """
            (
                subLayers = [@./anim.usda@, @@@./lighting@3.usda@@@ (offset = 10; scale = 2)]
            )
            def Xform "World" {
                def "Crate" (
                    prepend references = [
                        @@@../lib/Crate@12/Crate.usda@@@ (customData = {string why = "hero"}),
                        @@@../lib/Crate@12/Crate.usda@@@</Crate/Inner> (offset = 5)
                    ]
                    delete references = @@@../lib/Crate@12/Crate.usda@@@</Old>
                    prepend payload = @@@../lib/Crate@12/Crate.usda@@@
                ) {
                    asset tex = @@@../lib/Crate@12/wood.png@@@
                    asset tex.timeSamples = {1: @@@a@1.png@@@, 2: @@@a@2.png@@@}
                    asset[] textures = [@@@t@1/a.png@@@, @@@t@1/b.png@@@]
                }
                def "Switch" (
                    variants = {string v = "x"}
                    prepend variantSets = "v"
                ) {
                    variantSet "v" = {
                        "x" {
                            asset tex = @@@v@1/x.png@@@
                        }
                    }
                }
            }
        """)
        self.stage = Usd.Stage.Open(f"{d}/shot/shot.usda")
        self.root = self.stage.GetRootLayer()

    def snapshot(self):
        return {l.identifier: l.ExportToString() for l in self.stage.GetUsedLayers()}

    def assert_only_changed(self, before, layer):
        after = self.snapshot()
        changed = {k for k in before if k in after and before[k] != after[k]}
        self.assertEqual(changed, {layer.identifier})

    def roundtrip(self, site, new):
        """Write `new`, then write the old text back: the layer must be byte-identical."""
        layer = Sdf.Layer.Find(site.layer)
        text = layer.ExportToString()
        before = self.snapshot()
        now = rp.replace_path(site, new, self.stage)
        self.assert_only_changed(before, layer)
        rp.replace_path(now, site.asset_path, self.stage)
        self.assertEqual(layer.ExportToString(), text)
        rp.replace_path(site, new, self.stage)


class Attributes(Fixture):
    def attr(self, path="/World/Crate.tex"):
        return self.stage.GetAttributeAtPath(path)

    def test_default_value(self):
        sites = rp.attribute_sites(self.stage, self.attr())
        local = [s for s in sites if s.scope == "local" and s.time is None]
        self.assertEqual(len(local), 1)
        self.roundtrip(local[0], "../lib/Crate@14/wood.png")
        self.assertTrue(self.attr().Get().path.endswith("Crate@14/wood.png"))

    def test_one_time_sample(self):
        site = [s for s in rp.attribute_sites(self.stage, self.attr()) if s.time == 2][0]
        self.roundtrip(site, "a@9.png")
        self.assertEqual(self.attr().Get(1).path, "a@1.png")
        self.assertEqual(self.attr().Get(2).path, "a@9.png")

    def test_one_array_element(self):
        sites = rp.attribute_sites(self.stage, self.attr("/World/Crate.textures"))
        self.assertEqual([s.element for s in sites], [0, 1])
        self.roundtrip(sites[1], "t@2/b.png")
        self.assertEqual([a.path for a in self.attr("/World/Crate.textures").Get()], ["t@1/a.png", "t@2/b.png"])

    def test_inside_a_variant(self):
        site = rp.attribute_sites(self.stage, self.attr("/World/Switch.tex"))[0]
        self.assertEqual(str(site.spec), "/World/Switch{v=x}.tex")
        self.roundtrip(site, "v@2/x.png")

    def test_value_from_inside_a_reference_is_refused(self):
        # /World/Crate/Inner has no local opinion: its only site is in Crate@12.
        sites = rp.attribute_sites(self.stage, self.stage.GetAttributeAtPath("/World/Crate.tex"))
        arc = [s for s in sites if s.scope == "arc"]
        self.assertTrue(arc and "Crate.usda" in arc[0].layer)
        with self.assertRaisesRegex(rp.Refused, "references"):
            rp.replace_path(arc[0], "x.png", self.stage)

    def test_stale_site_is_refused(self):
        site = [s for s in rp.attribute_sites(self.stage, self.attr()) if s.time is None and s.scope == "local"][0]
        rp.replace_path(site, "elsewhere.png", self.stage)
        with self.assertRaisesRegex(rp.Refused, "changed since"):
            rp.replace_path(site, "again.png", self.stage)


class Arcs(Fixture):
    def sites(self, path="/World/Crate", kind=rp.REFERENCE):
        return [s for s in rp.arc_sites(self.stage, self.stage.GetPrimAtPath(path)) if s.kind == kind]

    def test_reference_keeps_everything_else(self):
        hero = [s for s in self.sites() if s.layer == self.root.identifier and s.part == "prepended"][0]
        self.roundtrip(hero, "../lib/Crate@14/Crate.usda")
        items = self.root.GetPrimAtPath("/World/Crate").referenceList.prependedItems
        self.assertEqual(items[0].assetPath, "../lib/Crate@14/Crate.usda")
        self.assertEqual(dict(items[0].customData), {"why": "hero"})
        # The second entry names the same file: addressed by position, so untouched.
        self.assertEqual(items[1].assetPath, "../lib/Crate@12/Crate.usda")
        self.assertEqual(items[1].layerOffset.offset, 5)

    def test_delete_entry_is_a_site_of_its_own(self):
        deleted = [s for s in self.sites() if s.part == "deleted"]
        self.assertEqual(len(deleted), 1)
        hero = [s for s in self.sites() if s.layer == self.root.identifier and s.part == "prepended"][0]
        rp.replace_path(hero, "../lib/Crate@14/Crate.usda", self.stage)
        still = self.root.GetPrimAtPath("/World/Crate").referenceList.deletedItems[0]
        self.assertEqual(still.assetPath, "../lib/Crate@12/Crate.usda")

    def test_composed_result_follows(self):
        hero = [s for s in self.sites() if s.layer == self.root.identifier and s.part == "prepended"][0]
        rp.replace_path(hero, "../lib/Crate@14/Crate.usda", self.stage)
        layers = [l.identifier for l in self.stage.GetUsedLayers()]
        self.assertTrue(any("Crate@14" in l for l in layers))

    def test_reference_in_a_weaker_sublayer_is_written_there(self):
        anim = [s for s in self.sites() if s.layer.endswith("anim.usda")]
        self.assertEqual(len(anim), 1)
        self.assertNotEqual(self.stage.GetEditTarget().GetLayer().identifier, anim[0].layer)
        self.roundtrip(anim[0], "../lib/Crate@14/Crate.usda")

    def test_payload_stays_loaded(self):
        site = self.sites(kind=rp.PAYLOAD)[0]
        self.assertIn(Sdf.Path("/World/Crate"), self.stage.GetLoadSet())
        rp.replace_path(site, "../lib/Crate@14/Crate.usda", self.stage)
        self.assertTrue(self.stage.GetPrimAtPath("/World/Crate").IsLoaded())

    def test_nested_reference_is_refused(self):
        nested = [s for s in self.sites("/World/Crate/Inner") if s.scope == "arc"]
        self.assertTrue(nested)
        with self.assertRaisesRegex(rp.Refused, "references"):
            rp.replace_path(nested[0], "../Bolt@2/Bolt.usda", self.stage)

    def test_nested_reference_cant_be_overridden_from_the_shot(self):
        """Why refusing is the only honest answer for a nested arc: a delete + prepend
        authored on the shot's prim doesn't reach the list op inside Crate.usda."""
        spec = Sdf.CreatePrimInLayer(self.root, "/World/Crate/Inner")
        spec.referenceList.deletedItems = [Sdf.Reference("../Bolt@1/Bolt.usda")]
        spec.referenceList.prependedItems = [Sdf.Reference(os.path.join(self.dir, "lib/Bolt@2/Bolt.usda"))]
        v = self.stage.GetPrimAtPath("/World/Crate/Inner").GetAttribute("v").Get()
        self.assertEqual(v, "2")  # the new one is strongest...
        used = [l.identifier for l in self.stage.GetUsedLayers()]
        self.assertTrue(any("Bolt@1" in l for l in used))  # ...but the old one is still composed


class Sublayers(Fixture):
    def site(self, name="lighting"):
        return [s for s in rp.sublayer_sites(self.stage) if name in s.asset_path][0]

    def test_offset_kept_and_stack_follows(self):
        self.roundtrip(self.site(), "./lighting@4.usda")
        self.assertEqual(self.root.subLayerOffsets[1], Sdf.LayerOffset(10, 2))
        self.assertEqual(self.stage.GetPrimAtPath("/World").GetAttribute("from").Get(), "lighting@4")

    def test_edit_target_is_refused(self):
        target = Sdf.Layer.FindRelativeToLayer(self.root, "./lighting@3.usda")
        self.stage.SetEditTarget(target)
        with self.assertRaisesRegex(rp.Refused, "edit target"):
            rp.replace_path(self.site(), "./lighting@4.usda", self.stage)

    def test_edit_target_unguarded_is_lost(self):
        """What the guard prevents: once its path is rewritten, nothing holds the old
        sublayer, so USD drops it, unsaved edits and all, and the edit target dies."""
        target = Sdf.Layer.FindRelativeToLayer(self.root, "./lighting@3.usda")
        identifier = target.identifier
        self.stage.SetEditTarget(target)
        self.stage.GetPrimAtPath("/World").CreateAttribute("unsaved", Sdf.ValueTypeNames.Int).Set(1)
        rp.replace_path(self.site(), "./lighting@4.usda")  # no stage: no guard
        self.assertIsNone(Sdf.Layer.Find(identifier))
        self.assertFalse(self.stage.GetEditTarget().IsValid())

    def test_unsaved_sublayer_is_refused(self):
        held = Sdf.Layer.FindRelativeToLayer(self.root, "./lighting@3.usda")
        held.GetPrimAtPath("/World").SetInfo("comment", "unsaved")
        with self.assertRaisesRegex(rp.Refused, "unsaved"):
            rp.replace_path(self.site(), "./lighting@4.usda", self.stage)

    def test_duplicate_refused(self):
        with self.assertRaisesRegex(rp.Refused, "already a sublayer"):
            rp.replace_path(self.site(), "./anim.usda", self.stage)

    def test_read_only_layer_refused(self):
        self.root.SetPermissionToEdit(False)
        with self.assertRaisesRegex(rp.Refused, "can't be edited"):
            rp.replace_path(self.site(), "./lighting@4.usda", self.stage)


class Shared(Fixture):
    """A live layer as the shared stage has it: the strongest sublayer of the session layer."""

    def setUp(self):
        super().setUp()
        # Named beside the root, as SHARED_STAGE.md §13 settled, but in a folder of its own
        # here so a relative path has to be re-anchored.
        self.live = Sdf.Layer.CreateNew(f"{self.dir}/shot/live/live.usda")
        self.stage.GetSessionLayer().subLayerPaths.insert(0, self.live.identifier)
        self.stage.SetEditTarget(self.live)

    def test_attribute_override(self):
        site = [s for s in rp.attribute_sites(self.stage, self.stage.GetAttributeAtPath("/World/Crate.tex"))
                if s.time is None and s.scope == "local"][0]
        text = self.root.ExportToString()
        rp.override_path(site, "../lib/Crate@14/wood.png", self.live)
        self.assertEqual(self.root.ExportToString(), text)  # nothing below changes
        self.assertTrue(self.stage.GetAttributeAtPath("/World/Crate.tex").Get().path.endswith("Crate@14/wood.png"))

    def test_override_of_one_sample_keeps_the_others(self):
        site = [s for s in rp.attribute_sites(self.stage, self.stage.GetAttributeAtPath("/World/Crate.tex"))
                if s.time == 2][0]
        rp.override_path(site, "a@9.png", self.live)
        attr = self.stage.GetAttributeAtPath("/World/Crate.tex")
        self.assertEqual((attr.Get(1).path, attr.Get(2).path), ("a@1.png", "a@9.png"))

    def test_reference_override_moves_it_to_the_front(self):
        prim = self.stage.GetPrimAtPath("/World/Crate")
        sites = [s for s in rp.arc_sites(self.stage, prim) if s.kind == rp.REFERENCE and s.part == "prepended"
                 and s.layer == self.root.identifier]
        second = sites[1]  # </Crate/Inner> (offset = 5)
        rp.override_path(second, "../lib/Crate@14/Crate.usda", self.live)
        refs = prim.GetPrimIndex().rootNode.children
        paths = [n.layerStack.identifier.rootLayer.identifier for n in refs if n.arcType == Pcp.ArcTypeReference]
        self.assertIn("Crate@14", paths[0])  # was second, now strongest
        written = self.live.GetPrimAtPath("/World/Crate").referenceList.prependedItems[0].assetPath
        self.assertEqual(written, "../../lib/Crate@14/Crate.usda")  # re-anchored to live/

    def test_sublayer_refused(self):
        with self.assertRaisesRegex(rp.Refused, "shared"):
            rp.override_path(rp.sublayer_sites(self.stage)[1], "./lighting@4.usda", self.live)


class Text(unittest.TestCase):
    def test_at_signs_round_trip_in_usda(self):
        """A path with '@' in it is written between @@@ in .usda, and reads back."""
        layer = Sdf.Layer.CreateAnonymous(".usda")
        layer.subLayerPaths.append("Base@3/base.usda")
        self.assertIn("@@@Base@3/base.usda@@@", layer.ExportToString())
        again = Sdf.Layer.CreateAnonymous(".usda")
        again.ImportFromString(layer.ExportToString())
        self.assertEqual(list(again.subLayerPaths), ["Base@3/base.usda"])


if __name__ == "__main__":
    unittest.main()
