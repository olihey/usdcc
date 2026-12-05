"""SketchFabFix: Tools > Sketchfab > Fix material.

Sketchfab's USD exports author ``material:binding`` relationships without
applying ``MaterialBindingAPI``, so USD (and Hydra) ignore those bindings and
the model renders without its materials. This applies the API schema to every
prim that has a binding but not the schema.
"""

from pxr import Usd, UsdShade

import usdcc.app
import usdcc.usd

BINDING_PREFIX = "material:binding"

PLUGIN = None


def _has_binding(prim):
    """True if the prim authors a material binding: direct, for a purpose
    (``material:binding:full``) or a collection binding."""
    for rel in prim.GetRelationships():
        name = rel.GetName()
        if (name == BINDING_PREFIX or name.startswith(BINDING_PREFIX + ":")) and rel.GetTargets():
            return True
    return False


def fix_materials(stage):
    """Applies MaterialBindingAPI where it is missing. Returns the fixed paths."""
    fixed = []
    # TraverseAll also reaches inactive, unloaded and abstract prims. Instance
    # proxies are skipped: they can't be edited.
    for prim in stage.TraverseAll():
        if prim.HasAPI(UsdShade.MaterialBindingAPI) or not _has_binding(prim):
            continue
        UsdShade.MaterialBindingAPI.Apply(prim)
        fixed.append(prim.GetPath())
    return fixed


def fix_material():
    stage = usdcc.usd.current_stage()
    if stage is None:
        PLUGIN.log.warning("Fix material: no stage is open")
        return
    fixed = fix_materials(stage)
    if fixed:
        PLUGIN.log.info("Fix material: applied MaterialBindingAPI to %d prim(s)" % len(fixed))
        for path in fixed:
            PLUGIN.log.debug("  %s" % path)
    else:
        PLUGIN.log.info("Fix material: nothing to fix")


def activate(plugin):
    global PLUGIN
    PLUGIN = plugin
    usdcc.app.add_menu_action(
        "Tools/Sketchfab/Fix material",
        fix_material,
        tip="Apply MaterialBindingAPI to prims that bind a material without it",
    )
